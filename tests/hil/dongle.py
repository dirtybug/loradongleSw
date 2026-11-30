"""PySerial client and FT4232H port discovery for the STM32G0B1 Dual-Band LoRa Dongle."""

from __future__ import annotations

from dataclasses import dataclass
import time
from typing import Dict, List, Optional

import serial  # type: ignore
from serial.tools import list_ports  # type: ignore

from protocols import RadioPreset


class DongleError(RuntimeError):
    """Raised when the dongle returns ERROR or times out on an AT command."""


@dataclass(frozen=True)
class DonglePorts:
    """COM ports mapped to the dongle's 4 FT4232H UART channels."""

    ctrl: str
    data433: Optional[str] = None
    data868: Optional[str] = None
    mesh: Optional[str] = None


class SerialPort:
    """Thin wrapper over pyserial.Serial matching usart.c (115200 8N1, RTS/CTS)."""

    def __init__(self, port: str, baudrate: int = 115200, rtscts: bool = True, timeout: float = 0.05):
        self.device = port
        self._ser = serial.Serial(
            port=port,
            baudrate=baudrate,
            bytesize=serial.EIGHTBITS,
            parity=serial.PARITY_NONE,
            stopbits=serial.STOPBITS_ONE,
            rtscts=rtscts,
            timeout=timeout,
            write_timeout=1.0,
        )

    def write(self, data: bytes) -> int:
        return int(self._ser.write(data))

    def read(self, size: int = 1) -> bytes:
        return bytes(self._ser.read(size))

    def reset_input_buffer(self) -> None:
        self._ser.reset_input_buffer()

    def close(self) -> None:
        self._ser.close()


class DongleClient:
    """High-level AT control + binary socket interface to the LoRa Dual-Band dongle."""

    def __init__(
        self,
        ctrl: SerialPort,
        data433: Optional[SerialPort] = None,
        data868: Optional[SerialPort] = None,
        mesh: Optional[SerialPort] = None,
    ) -> None:
        self.ctrl = ctrl
        self.data_ports: Dict[int, Optional[SerialPort]] = {433: data433, 868: data868}
        self.mesh_port = mesh

    def close(self) -> None:
        for port in (self.ctrl, self.data_ports[433], self.data_ports[868], self.mesh_port):
            if port is not None:
                port.close()

    def flush_data_buffers(self) -> None:
        for port in (self.data_ports[433], self.data_ports[868], self.mesh_port):
            if port is not None:
                port.reset_input_buffer()

    def send_at(self, command: str, timeout: float = 2.0, allow_error: bool = False) -> List[str]:
        """Send one AT command over USART1 CTRL and return payload lines before OK."""
        self.ctrl.reset_input_buffer()
        self.ctrl.write((command.strip() + "\r\n").encode("ascii"))
        deadline = time.monotonic() + timeout
        buf = bytearray()
        lines: List[str] = []
        while time.monotonic() < deadline:
            chunk = self.ctrl.read(128)
            if chunk:
                buf.extend(chunk)
                while b"\n" in buf:
                    idx = buf.find(b"\n")
                    line = bytes(buf[:idx]).decode("ascii", errors="replace").strip()
                    del buf[: idx + 1]
                    if not line:
                        continue
                    if line == "OK":
                        return lines
                    if line == "ERROR":
                        if allow_error:
                            return ["ERROR"]
                        raise DongleError(f"AT command failed: {command!r} -> ERROR")
                    lines.append(line)
        raise DongleError(f"AT command timed out: {command!r} (partial={lines!r})")

    def power(self, band: int, enable: bool) -> None:
        self.send_at(f"AT+{band}PWR={1 if enable else 0}")

    def power_all(self, enable: bool) -> None:
        self.send_at(f"AT+ALLPWR={1 if enable else 0}")

    def set_data_mode(self, band: int, mode: str) -> None:
        self.send_at(f"AT+{band}DATA={mode}")

    def set_mesh(self, route: str) -> None:
        self.send_at(f"AT+MESH={route}")

    def configure_preset(self, preset: RadioPreset, data_mode: str = "SOCK") -> None:
        """Power on the preset's band, configure SX126x LoRa parameters, and enter RX."""
        b = preset.band
        self.power(b, True)
        self.send_at(f"AT+{b}MODE=STBY")
        self.send_at(f"AT+{b}FREQ={preset.freq_hz}")
        self.send_at(f"AT+{b}CFG={preset.sf},{preset.bw_khz},{preset.cr}")
        self.send_at(f"AT+{b}PKT={preset.preamble},{int(preset.crc_on)},{int(preset.iq_invert)}")
        self.send_at(f"AT+{b}SYNC=0x{preset.sync_word:04X}")
        self.send_at(f"AT+{b}TXP={preset.tx_power_dbm}")
        self.send_at(f"AT+{b}DATA={data_mode}")
        self.send_at(f"AT+{b}MODE=RX")

    def get_stat(self, band: int) -> str:
        lines = self.send_at(f"AT+{band}STAT")
        return lines[0] if lines else ""

    def send_at_hex(self, band: int, payload: bytes) -> None:
        self.send_at(f"AT+{band}SEND={payload.hex().upper()}")

    def send_socket(self, band: int, payload: bytes) -> None:
        port = self.data_ports.get(band)
        if port is None:
            raise RuntimeError(f"DATA_{band} serial port is not open")
        port.write(payload)

    def recv_socket(self, band: int, timeout: float = 1.0, idle_gap: float = 0.04) -> bytes:
        port = self.data_ports.get(band)
        if port is None:
            raise RuntimeError(f"DATA_{band} serial port is not open")
        return _read_frame(port, timeout=timeout, idle_gap=idle_gap)

    def recv_mesh(self, timeout: float = 1.0, idle_gap: float = 0.04) -> bytes:
        if self.mesh_port is None:
            raise RuntimeError("MESH serial port is not open")
        return _read_frame(self.mesh_port, timeout=timeout, idle_gap=idle_gap)


def _read_frame(port: SerialPort, timeout: float, idle_gap: float) -> bytes:
    """Read one UART payload burst delimited by an inter-byte idle gap (RTO/IDLE framing)."""
    deadline = time.monotonic() + timeout
    out = bytearray()
    last_rx = 0.0
    while time.monotonic() < deadline:
        chunk = port.read(256)
        if chunk:
            out.extend(chunk)
            last_rx = time.monotonic()
        elif out and (time.monotonic() - last_rx) >= idle_gap:
            break
    return bytes(out)


def _ftdi_base_serial(serial_number: Optional[str]) -> Optional[str]:
    if not serial_number:
        return None
    if len(serial_number) > 1 and serial_number[-1] in "ABCD":
        return serial_number[:-1]
    return serial_number


def discover_dongle_ports(baudrate: int = 115200, rtscts: bool = True) -> Optional[DonglePorts]:
    """Probe COM ports for AT+VER and map sibling FT4232H channels (CTRL, DATA433, DATA868, MESH)."""
    ports = list(list_ports.comports())
    ctrl_info = None
    for info in ports:
        try:
            sp = SerialPort(info.device, baudrate=baudrate, rtscts=rtscts, timeout=0.05)
        except Exception:
            continue
        try:
            client = DongleClient(sp)
            lines = client.send_at("AT+VER", timeout=0.5)
            if any("LoRa_DualBand" in line for line in lines):
                ctrl_info = info
                break
        except Exception:
            pass
        finally:
            sp.close()

    if ctrl_info is None:
        return None

    base = _ftdi_base_serial(ctrl_info.serial_number)
    siblings: Dict[str, str] = {}
    if base:
        for info in ports:
            if _ftdi_base_serial(info.serial_number) == base and info.serial_number:
                suffix = info.serial_number[-1]
                if suffix in "ABCD":
                    siblings[suffix] = str(info.device)

    # Default FT4232H channel mapping: A=CTRL(USART1), B=DATA_433(USART2), C=DATA_868(USART3), D=MESH(USART5)
    return DonglePorts(
        ctrl=str(ctrl_info.device),
        data433=siblings.get("B"),
        data868=siblings.get("C"),
        mesh=siblings.get("D"),
    )
