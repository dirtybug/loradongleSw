"""HIL tests for connecting the LoRa Dual-Band dongle to real MeshCore networks."""

from __future__ import annotations

import time

import pytest

from dongle import DongleClient
from protocols import (
    MESHCORE_EU433_NARROW,
    MESHCORE_EU868_NARROW,
    MESHCORE_EU868_WIDE,
    MESHCORE_PUBLIC_KEY,
    MESHCORE_SYNC_WORD,
    MeshCoreNodeType,
    MeshCorePacket,
    MeshCorePayloadType,
    MeshCoreRouteType,
    RadioPreset,
    meshcore_build_advert,
    meshcore_channel_hash,
    meshcore_channel_key,
    meshcore_decode_advert,
    meshcore_decrypt_grp_txt,
    meshcore_encrypt_grp_txt,
)


pytestmark = [pytest.mark.hil, pytest.mark.meshcore]


def test_meshcore_public_grp_txt_crypto_roundtrip() -> None:
    assert meshcore_channel_hash(MESHCORE_PUBLIC_KEY) == 0x11
    assert meshcore_channel_key("#Public") == MESHCORE_PUBLIC_KEY

    pkt = meshcore_encrypt_grp_txt(
        sender_name="LoRaDongle",
        text="Ola MeshCore!",
        channel_key=MESHCORE_PUBLIC_KEY,
        timestamp=1_735_000_000,
    )
    raw = pkt.encode()
    decoded_pkt = MeshCorePacket.decode(raw)
    assert decoded_pkt.route_type == MeshCoreRouteType.FLOOD
    assert decoded_pkt.payload_type == MeshCorePayloadType.GRP_TXT

    msg = meshcore_decrypt_grp_txt(decoded_pkt, MESHCORE_PUBLIC_KEY)
    assert msg.channel_hash == 0x11
    assert msg.timestamp == 1_735_000_000
    assert msg.txt_type == 0
    assert msg.text == "LoRaDongle: Ola MeshCore!"

    # Tampered ciphertext must fail 2-byte HMAC-SHA256 verification
    bad = bytearray(raw)
    bad[-1] ^= 0x01
    with pytest.raises(ValueError, match="HMAC"):
        meshcore_decrypt_grp_txt(MeshCorePacket.decode(bytes(bad)), MESHCORE_PUBLIC_KEY)


def test_meshcore_advert_ed25519_roundtrip() -> None:
    pkt = meshcore_build_advert(
        name="LoRaDongle_HIL",
        node_type=MeshCoreNodeType.CHAT,
        timestamp=1_735_000_123,
        lat_deg=38.7223,
        lon_deg=-9.1393,
    )
    decoded_pkt = MeshCorePacket.decode(pkt.encode())
    advert = meshcore_decode_advert(decoded_pkt)
    assert advert.signature_valid is True
    assert advert.node_type == MeshCoreNodeType.CHAT
    assert advert.name == "LoRaDongle_HIL"
    assert advert.timestamp == 1_735_000_123
    assert advert.lat_deg == pytest.approx(38.7223, abs=1e-5)
    assert advert.lon_deg == pytest.approx(-9.1393, abs=1e-5)

    # Tampered name invalidates Ed25519 signature
    tampered = bytearray(pkt.encode())
    tampered[-1] ^= 0x01
    bad_advert = meshcore_decode_advert(MeshCorePacket.decode(bytes(tampered)))
    assert bad_advert.signature_valid is False


@pytest.mark.parametrize(
    "preset",
    [MESHCORE_EU868_NARROW, MESHCORE_EU868_WIDE, MESHCORE_EU433_NARROW],
    ids=lambda p: p.name,
)
def test_meshcore_configure_dongle_preset(clean_dongle: DongleClient, preset: RadioPreset) -> None:
    clean_dongle.configure_preset(preset, data_mode="SOCK")
    b = preset.band

    assert clean_dongle.send_at(f"AT+{b}PWR?") == [f"+{b}PWR:1"]
    assert clean_dongle.send_at(f"AT+{b}FREQ?") == [f"+{b}FREQ:{preset.freq_hz}"]
    assert clean_dongle.send_at(f"AT+{b}CFG?") == [f"+{b}CFG:SF={preset.sf},BW={preset.bw_khz},CR={preset.cr}"]
    assert clean_dongle.send_at(f"AT+{b}PKT?") == [
        f"+{b}PKT:PRE={preset.preamble},CRC={int(preset.crc_on)},IQ={int(preset.iq_invert)}"
    ]
    assert clean_dongle.send_at(f"AT+{b}SYNC?") == [f"+{b}SYNC:0x{MESHCORE_SYNC_WORD:04X}"]
    assert clean_dongle.send_at(f"AT+{b}TXP?") == [f"+{b}TXP:{preset.tx_power_dbm}"]
    assert clean_dongle.send_at(f"AT+{b}DATA?") == [f"+{b}DATA:SOCK"]
    assert clean_dongle.send_at(f"AT+{b}MODE?") == [f"+{b}MODE:RX"]

    # Verify SX126x sync word registers 0x0740/0x0741 match private 0x12 (0x1424)
    assert clean_dongle.send_at(f"AT+{b}REG=0x0740") == [f"+{b}REG:0x0740,0x14"]
    assert clean_dongle.send_at(f"AT+{b}REG=0x0741") == [f"+{b}REG:0x0741,0x24"]


@pytest.mark.air_tx
def test_meshcore_tx_advert_and_public_message(clean_dongle: DongleClient, tx_allowed: bool) -> None:
    """Broadcast a real signed MeshCore ADVERT and encrypted #Public GRP_TXT frame."""
    if not tx_allowed:
        pytest.skip("Live RF TX skipped (pass --tx-enable with antenna attached to transmit).")

    clean_dongle.configure_preset(MESHCORE_EU868_NARROW, data_mode="SOCK")

    advert_raw = meshcore_build_advert(name="LoRaDongle_HIL").encode()
    msg_raw = meshcore_encrypt_grp_txt(
        sender_name="LoRaDongle_HIL",
        text=f"HIL ping {int(time.time())}",
    ).encode()

    # Path 1: TX signed ADVERT via AT+868SEND
    clean_dongle.send_at_hex(868, advert_raw)
    time.sleep(0.5)

    # Path 2: TX encrypted #Public GRP_TXT via DATA_868 socket UART (or AT fallback)
    if clean_dongle.data_ports[868] is not None:
        clean_dongle.send_socket(868, msg_raw)
    else:
        clean_dongle.send_at_hex(868, msg_raw)


@pytest.mark.air_rx
def test_meshcore_rx_and_decrypt_live_air(clean_dongle: DongleClient, air_listen_s: float) -> None:
    """Listen on MeshCore EU868 Narrow, decode incoming frames, and decrypt #Public / ADVERT."""
    if air_listen_s <= 0.0:
        pytest.skip("Pass --air-listen-s <seconds> with --data868-port to capture live MeshCore packets.")
    if clean_dongle.data_ports[868] is None:
        pytest.skip("Pass --data868-port COMx (or --auto-port with FT4232H) to receive on DATA_868.")

    clean_dongle.configure_preset(MESHCORE_EU868_NARROW, data_mode="SOCK")
    clean_dongle.set_mesh("868")
    assert clean_dongle.send_at("AT+MESH?") == ["+MESH:868"]

    raw = clean_dongle.recv_socket(868, timeout=air_listen_s)
    assert len(raw) >= 2, f"No MeshCore packet received within {air_listen_s:.1f}s on 869.618 MHz"
    pkt = MeshCorePacket.decode(raw)
    assert pkt.route_type in set(MeshCoreRouteType)

    if pkt.payload_type == MeshCorePayloadType.ADVERT:
        advert = meshcore_decode_advert(pkt)
        assert advert.signature_valid, "Received MeshCore ADVERT failed Ed25519 signature check"
    elif pkt.payload_type == MeshCorePayloadType.GRP_TXT and pkt.payload and pkt.payload[0] == 0x11:
        msg = meshcore_decrypt_grp_txt(pkt, MESHCORE_PUBLIC_KEY)
        assert len(msg.text) > 0
