"""HIL smoke & control-plane tests for the STM32G0B1 Dual-Band LoRa Dongle."""

from __future__ import annotations

import pytest

from dongle import DongleClient


pytestmark = pytest.mark.hil


def test_at_ping_and_version(clean_dongle: DongleClient) -> None:
    assert clean_dongle.send_at("AT") == []
    ver = clean_dongle.send_at("AT+VER")
    assert len(ver) == 1
    assert ver[0].startswith("+VER:LoRa_DualBand")
    assert "433+868" in ver[0]


def test_sys_help_and_led(clean_dongle: DongleClient) -> None:
    sys_lines = clean_dongle.send_at("AT+SYS")
    assert len(sys_lines) == 1
    assert sys_lines[0].startswith("+SYS:USB=")

    assert clean_dongle.send_at("AT+HELP") == ["+HELP:GROUPS=SYS,433,868,ALL (AT+HELP=<GROUP>)"]

    clean_dongle.send_at("AT+LED=1")
    assert clean_dongle.send_at("AT+LED?") == ["+LED:1"]
    clean_dongle.send_at("AT+LED=0")
    assert clean_dongle.send_at("AT+LED?") == ["+LED:0"]


def test_dual_band_power_coex_and_registers(clean_dongle: DongleClient) -> None:
    clean_dongle.send_at("AT+COEX=1")
    assert clean_dongle.send_at("AT+COEX?") == ["+COEX:1"]

    clean_dongle.power_all(True)
    assert clean_dongle.send_at("AT+ALLPWR?") == ["+ALLPWR:1,1"]
    assert clean_dongle.send_at("AT+ALLMODE?") == ["+ALLMODE:RX,RX"]

    # Read SX1268 (433) and SX1262 (868) sync word MSB register 0x0740 over SPI
    for band in (433, 868):
        clean_dongle.send_at(f"AT+{band}SYNC=0x1424")
        reg = clean_dongle.send_at(f"AT+{band}REG=0x0740")
        assert reg == [f"+{band}REG:0x0740,0x14"]

    clean_dongle.power_all(False)
    assert clean_dongle.send_at("AT+ALLPWR?") == ["+ALLPWR:0,0"]


def test_invalid_commands_return_error(clean_dongle: DongleClient) -> None:
    assert clean_dongle.send_at("AT+UNKNOWN", allow_error=True) == ["ERROR"]
    assert clean_dongle.send_at("AT+433FREQ=868100000", allow_error=True) == ["ERROR"]
    assert clean_dongle.send_at("AT+868FREQ=433125000", allow_error=True) == ["ERROR"]
    assert clean_dongle.send_at("AT+433DATA=SOCK", allow_error=True) == ["ERROR"]
