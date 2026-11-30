"""Pytest fixtures and CLI options for real-hardware LoRa Dual-Band Dongle HIL tests."""

from __future__ import annotations

import os
from pathlib import Path
import sys

import pytest

_HIL_DIR = Path(__file__).resolve().parent
if str(_HIL_DIR) not in sys.path:
    sys.path.insert(0, str(_HIL_DIR))

from dongle import DongleClient, SerialPort, discover_dongle_ports


def pytest_addoption(parser: pytest.Parser) -> None:
    group = parser.getgroup("lora-hil", "LoRa Dual-Band Dongle HIL options")
    group.addoption(
        "--ctrl-port",
        default=os.environ.get("LORA_CTRL_PORT", ""),
        help="COM port for USART1 AT_CONTROL (or env LORA_CTRL_PORT).",
    )
    group.addoption(
        "--data433-port",
        default=os.environ.get("LORA_DATA433_PORT", ""),
        help="COM port for USART2 DATA_433 (or env LORA_DATA433_PORT).",
    )
    group.addoption(
        "--data868-port",
        default=os.environ.get("LORA_DATA868_PORT", ""),
        help="COM port for USART3 DATA_868 (or env LORA_DATA868_PORT).",
    )
    group.addoption(
        "--mesh-port",
        default=os.environ.get("LORA_MESH_PORT", ""),
        help="COM port for USART5 MESH (or env LORA_MESH_PORT).",
    )
    group.addoption(
        "--baud",
        type=int,
        default=int(os.environ.get("LORA_BAUD", "115200")),
        help="UART baudrate (default: 115200).",
    )
    group.addoption(
        "--no-rtscts",
        action="store_true",
        default=os.environ.get("LORA_NO_RTSCTS", "") == "1",
        help="Disable RTS/CTS hardware flow control (default: enabled, matching usart.c).",
    )
    group.addoption(
        "--auto-port",
        action="store_true",
        default=False,
        help="Auto-probe COM ports for a dongle answering AT+VER and sibling FT4232H channels.",
    )
    group.addoption(
        "--tx-enable",
        action="store_true",
        default=False,
        help="Allow live RF transmission tests on real hardware (requires antennas attached).",
    )
    group.addoption(
        "--air-listen-s",
        type=float,
        default=0.0,
        help="Seconds to listen for real over-the-air MeshCore/Meshtastic packets (0 = skip live air RX).",
    )


def pytest_configure(config: pytest.Config) -> None:
    config.addinivalue_line("markers", "hil: Hardware-in-the-loop dongle test (requires board)")
    config.addinivalue_line("markers", "meshcore: MeshCore RF preset & framing test")
    config.addinivalue_line("markers", "meshtastic: Meshtastic RF preset & framing test")
    config.addinivalue_line("markers", "air_tx: Transmits a live LoRa frame (requires --tx-enable)")
    config.addinivalue_line("markers", "air_rx: Listens for live over-the-air LoRa packets")


@pytest.fixture(scope="session")
def dongle(request: pytest.FixtureRequest):
    """Real USB-UART connection to the STM32G0B1 Dual-Band LoRa dongle."""
    baud = request.config.getoption("--baud")
    rtscts = not request.config.getoption("--no-rtscts")
    ctrl_port = request.config.getoption("--ctrl-port")
    data433_port = request.config.getoption("--data433-port")
    data868_port = request.config.getoption("--data868-port")
    mesh_port = request.config.getoption("--mesh-port")

    if not ctrl_port and request.config.getoption("--auto-port"):
        found = discover_dongle_ports(baudrate=baud, rtscts=rtscts)
        if found is not None:
            ctrl_port = found.ctrl
            data433_port = data433_port or (found.data433 or "")
            data868_port = data868_port or (found.data868 or "")
            mesh_port = mesh_port or (found.mesh or "")

    if not ctrl_port:
        pytest.skip("Dongle nao ligado — passa --auto-port ou --ctrl-port COMx quando a placa estiver pronta.")

    client = DongleClient(
        ctrl=SerialPort(ctrl_port, baudrate=baud, rtscts=rtscts),
        data433=SerialPort(data433_port, baudrate=baud, rtscts=rtscts) if data433_port else None,
        data868=SerialPort(data868_port, baudrate=baud, rtscts=rtscts) if data868_port else None,
        mesh=SerialPort(mesh_port, baudrate=baud, rtscts=rtscts) if mesh_port else None,
    )
    try:
        yield client
    finally:
        try:
            client.power_all(False)
            client.set_mesh("OFF")
        except Exception:
            pass
        client.close()


@pytest.fixture
def clean_dongle(dongle: DongleClient) -> DongleClient:
    """Reset dongle radio power, mesh routing, and UART RX buffers around each HW test."""
    dongle.flush_data_buffers()
    yield dongle
    dongle.power_all(False)
    dongle.set_mesh("OFF")
    dongle.flush_data_buffers()


@pytest.fixture
def tx_allowed(request: pytest.FixtureRequest) -> bool:
    return bool(request.config.getoption("--tx-enable"))


@pytest.fixture
def air_listen_s(request: pytest.FixtureRequest) -> float:
    return float(request.config.getoption("--air-listen-s"))
