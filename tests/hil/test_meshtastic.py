"""HIL tests for connecting the LoRa Dual-Band dongle to real Meshtastic networks."""

from __future__ import annotations

import secrets
import time

import pytest

from dongle import DongleClient
from protocols import (
    MESHCORE_EU868_NARROW,
    MESHTASTIC_BROADCAST,
    MESHTASTIC_DEFAULT_PSK,
    MESHTASTIC_EU433_LONGFAST,
    MESHTASTIC_EU868_LONGFAST,
    MESHTASTIC_LONGFAST_CHANNEL_HASH,
    MESHTASTIC_SYNC_WORD,
    MeshtasticPacket,
    MeshtasticPortNum,
    RadioPreset,
    meshtastic_channel_hash,
    meshtastic_decrypt_data,
    meshtastic_encrypt_text,
)


pytestmark = [pytest.mark.hil, pytest.mark.meshtastic]


def test_meshtastic_longfast_aes_ctr_protobuf_roundtrip() -> None:
    assert meshtastic_channel_hash("LongFast", MESHTASTIC_DEFAULT_PSK) == 0x08

    pkt = meshtastic_encrypt_text(
        text="Ola Meshtastic!",
        from_node=0x11223344,
        packet_id=0xAABBCCDD,
        to_node=MESHTASTIC_BROADCAST,
        hop_limit=3,
    )
    raw = pkt.encode()
    assert len(raw) > 16
    assert b"Ola Meshtastic!" not in raw  # Must be encrypted on the air

    decoded_pkt = MeshtasticPacket.decode(raw)
    assert decoded_pkt.from_node == 0x11223344
    assert decoded_pkt.to_node == MESHTASTIC_BROADCAST
    assert decoded_pkt.channel_hash == MESHTASTIC_LONGFAST_CHANNEL_HASH

    data = meshtastic_decrypt_data(decoded_pkt, MESHTASTIC_DEFAULT_PSK)
    assert data.portnum == int(MeshtasticPortNum.TEXT_MESSAGE_APP)
    assert data.payload.decode("utf-8") == "Ola Meshtastic!"


@pytest.mark.parametrize(
    "preset",
    [MESHTASTIC_EU868_LONGFAST, MESHTASTIC_EU433_LONGFAST],
    ids=lambda p: p.name,
)
def test_meshtastic_configure_dongle_longfast(clean_dongle: DongleClient, preset: RadioPreset) -> None:
    clean_dongle.configure_preset(preset, data_mode="SOCK")
    b = preset.band

    assert clean_dongle.send_at(f"AT+{b}PWR?") == [f"+{b}PWR:1"]
    assert clean_dongle.send_at(f"AT+{b}FREQ?") == [f"+{b}FREQ:{preset.freq_hz}"]
    assert clean_dongle.send_at(f"AT+{b}CFG?") == [f"+{b}CFG:SF={preset.sf},BW={preset.bw_khz},CR={preset.cr}"]
    assert clean_dongle.send_at(f"AT+{b}PKT?") == [
        f"+{b}PKT:PRE={preset.preamble},CRC={int(preset.crc_on)},IQ={int(preset.iq_invert)}"
    ]
    assert clean_dongle.send_at(f"AT+{b}SYNC?") == [f"+{b}SYNC:0x{MESHTASTIC_SYNC_WORD:04X}"]
    assert clean_dongle.send_at(f"AT+{b}TXP?") == [f"+{b}TXP:{preset.tx_power_dbm}"]
    assert clean_dongle.send_at(f"AT+{b}DATA?") == [f"+{b}DATA:SOCK"]
    assert clean_dongle.send_at(f"AT+{b}MODE?") == [f"+{b}MODE:RX"]

    # Verify SX126x sync word registers 0x0740/0x0741 match Meshtastic 0x2B (0x24B4)
    assert clean_dongle.send_at(f"AT+{b}REG=0x0740") == [f"+{b}REG:0x0740,0x24"]
    assert clean_dongle.send_at(f"AT+{b}REG=0x0741") == [f"+{b}REG:0x0741,0xB4"]


def test_dual_band_simultaneous_meshtastic_433_and_meshcore_868(clean_dongle: DongleClient) -> None:
    """Run Meshtastic EU_433 on SX1268 and MeshCore EU_868 Narrow on SX1262 simultaneously."""
    clean_dongle.configure_preset(MESHTASTIC_EU433_LONGFAST, data_mode="SOCK")
    clean_dongle.configure_preset(MESHCORE_EU868_NARROW, data_mode="SOCK")
    clean_dongle.set_mesh("DUAL")

    assert clean_dongle.send_at("AT+ALLPWR?") == ["+ALLPWR:1,1"]
    assert clean_dongle.send_at("AT+ALLDATA?") == ["+ALLDATA:SOCK,SOCK"]
    assert clean_dongle.send_at("AT+ALLMODE?") == ["+ALLMODE:RX,RX"]
    assert clean_dongle.send_at("AT+MESH?") == ["+MESH:DUAL"]
    assert clean_dongle.send_at("AT+FREQ?") == [
        f"+FREQ:433={MESHTASTIC_EU433_LONGFAST.freq_hz},868={MESHCORE_EU868_NARROW.freq_hz}"
    ]
    assert clean_dongle.send_at("AT+433SYNC?") == ["+433SYNC:0x24B4"]
    assert clean_dongle.send_at("AT+868SYNC?") == ["+868SYNC:0x1424"]


@pytest.mark.air_tx
def test_meshtastic_tx_encrypted_text_message(clean_dongle: DongleClient, tx_allowed: bool) -> None:
    """Transmit a real AES-128-CTR encrypted Meshtastic LongFast TEXT_MESSAGE_APP frame."""
    if not tx_allowed:
        pytest.skip("Live RF TX skipped (pass --tx-enable with antenna attached to transmit).")

    clean_dongle.configure_preset(MESHTASTIC_EU868_LONGFAST, data_mode="SOCK")
    frame = meshtastic_encrypt_text(
        text=f"LoRaDongle HIL {int(time.time())}",
        from_node=0x4C4F5241,  # "LORA"
        packet_id=secrets.randbits(32) or 1,
        to_node=MESHTASTIC_BROADCAST,
        hop_limit=3,
    ).encode()

    if clean_dongle.data_ports[868] is not None:
        clean_dongle.send_socket(868, frame)
    else:
        clean_dongle.send_at_hex(868, frame)


@pytest.mark.air_rx
def test_meshtastic_rx_and_decrypt_live_air(clean_dongle: DongleClient, air_listen_s: float) -> None:
    """Listen on Meshtastic EU_868 LongFast and decrypt incoming default-PSK packets."""
    if air_listen_s <= 0.0:
        pytest.skip("Pass --air-listen-s <seconds> with --data868-port to capture live Meshtastic packets.")
    if clean_dongle.data_ports[868] is None:
        pytest.skip("Pass --data868-port COMx (or --auto-port with FT4232H) to receive on DATA_868.")

    clean_dongle.configure_preset(MESHTASTIC_EU868_LONGFAST, data_mode="SOCK")
    clean_dongle.set_mesh("868")

    raw = clean_dongle.recv_socket(868, timeout=air_listen_s)
    assert len(raw) >= 16, f"No Meshtastic packet received within {air_listen_s:.1f}s on 869.525 MHz"
    pkt = MeshtasticPacket.decode(raw)
    assert pkt.from_node != 0

    if pkt.channel_hash == MESHTASTIC_LONGFAST_CHANNEL_HASH and pkt.payload:
        data = meshtastic_decrypt_data(pkt, MESHTASTIC_DEFAULT_PSK)
        assert data.portnum >= 0
