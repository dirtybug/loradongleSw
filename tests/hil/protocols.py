"""LoRa RF presets, over-the-air framing, and real crypto for MeshCore & Meshtastic."""

from __future__ import annotations

from dataclasses import dataclass
from enum import IntEnum
import hashlib
import hmac
import struct
import time
from typing import Optional, Tuple

from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey, Ed25519PublicKey
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes


# ---------------------------------------------------------------------------
# LoRa Radio Presets
# ---------------------------------------------------------------------------


@dataclass(frozen=True)
class RadioPreset:
    """SX126x LoRa modulation and packet profile for the dual-band dongle."""

    name: str
    band: int           # 433 or 868
    freq_hz: int
    sf: int             # 5..12
    bw_khz: int         # 62 (62.5 kHz), 125, 250, 500
    cr: int             # 5..8 (4/5 .. 4/8)
    preamble: int       # symbols
    crc_on: bool
    iq_invert: bool
    sync_word: int      # SX126x 16-bit register (0x0740..0x0741)
    tx_power_dbm: int   # -9..22


def sx127x_sync_to_sx126x(sync_byte: int) -> int:
    """Convert an 8-bit SX127x LoRa sync word (e.g. 0x12, 0x2B) to SX126x 16-bit register."""
    hi = ((sync_byte >> 4) & 0x0F) << 4 | 0x04
    lo = (sync_byte & 0x0F) << 4 | 0x04
    return (hi << 8) | lo


MESHCORE_SYNC_WORD = sx127x_sync_to_sx126x(0x12)    # 0x1424
MESHTASTIC_SYNC_WORD = sx127x_sync_to_sx126x(0x2B)  # 0x24B4

MESHCORE_EU868_NARROW = RadioPreset(
    name="MeshCore_EU868_Narrow",
    band=868,
    freq_hz=869_618_000,
    sf=8,
    bw_khz=62,          # 62.5 kHz (SX126x reg 0x03)
    cr=8,               # 4/8
    preamble=16,
    crc_on=True,
    iq_invert=False,
    sync_word=MESHCORE_SYNC_WORD,
    tx_power_dbm=14,
)

MESHCORE_EU868_WIDE = RadioPreset(
    name="MeshCore_EU868_Wide",
    band=868,
    freq_hz=869_525_000,
    sf=11,
    bw_khz=250,
    cr=5,
    preamble=16,
    crc_on=True,
    iq_invert=False,
    sync_word=MESHCORE_SYNC_WORD,
    tx_power_dbm=14,
)

MESHCORE_EU433_NARROW = RadioPreset(
    name="MeshCore_EU433_Narrow",
    band=433,
    freq_hz=433_650_000,
    sf=8,
    bw_khz=62,
    cr=8,
    preamble=16,
    crc_on=True,
    iq_invert=False,
    sync_word=MESHCORE_SYNC_WORD,
    tx_power_dbm=10,
)

MESHTASTIC_EU868_LONGFAST = RadioPreset(
    name="Meshtastic_EU868_LongFast",
    band=868,
    freq_hz=869_525_000,
    sf=11,
    bw_khz=250,
    cr=5,
    preamble=16,
    crc_on=True,
    iq_invert=False,
    sync_word=MESHTASTIC_SYNC_WORD,
    tx_power_dbm=14,
)

MESHTASTIC_EU433_LONGFAST = RadioPreset(
    name="Meshtastic_EU433_LongFast",
    band=433,
    freq_hz=433_875_000,
    sf=11,
    bw_khz=250,
    cr=5,
    preamble=16,
    crc_on=True,
    iq_invert=False,
    sync_word=MESHTASTIC_SYNC_WORD,
    tx_power_dbm=10,
)


# ---------------------------------------------------------------------------
# MeshCore Over-The-Air Framing + Real Crypto (#Public GRP_TXT & Ed25519 ADVERT)
# ---------------------------------------------------------------------------

MESHCORE_PUBLIC_KEY = bytes.fromhex("8b3387e9c5cdea6ac9e5edbaa115cd72")


def meshcore_channel_key(name_or_key: str | bytes) -> bytes:
    """Return 16-byte MeshCore channel AES key (public key for '#Public', SHA-256[:16] for #hashtag)."""
    if isinstance(name_or_key, (bytes, bytearray)):
        if len(name_or_key) != 16:
            raise ValueError("MeshCore channel key must be 16 bytes")
        return bytes(name_or_key)
    if name_or_key.lower() in ("public", "#public"):
        return MESHCORE_PUBLIC_KEY
    tag = name_or_key if name_or_key.startswith("#") else f"#{name_or_key}"
    return hashlib.sha256(tag.encode("utf-8")).digest()[:16]


def meshcore_channel_hash(key: bytes) -> int:
    """Compute MeshCore 1-byte channel hash: SHA-256(key)[0] (0x11 for #Public)."""
    return hashlib.sha256(key).digest()[0]


class MeshCoreRouteType(IntEnum):
    TRANSPORT_FLOOD = 0x00
    FLOOD = 0x01
    DIRECT = 0x02
    TRANSPORT_DIRECT = 0x03


class MeshCorePayloadType(IntEnum):
    REQ = 0x00
    RESPONSE = 0x01
    TXT_MSG = 0x02
    ACK = 0x03
    ADVERT = 0x04
    GRP_TXT = 0x05
    GRP_DATA = 0x06
    ANON_REQ = 0x07
    PATH = 0x08
    TRACE = 0x09
    MULTIPART = 0x0A
    RAW_CUSTOM = 0x0F


class MeshCoreNodeType(IntEnum):
    NONE = 0
    CHAT = 1
    REPEATER = 2
    ROOM_SERVER = 3
    SENSOR = 4


@dataclass(frozen=True)
class MeshCorePacket:
    """MeshCore over-the-air frame."""

    route_type: MeshCoreRouteType
    payload_type: MeshCorePayloadType
    payload: bytes
    path: bytes = b""
    transport_codes: bytes = b""
    payload_ver: int = 0

    @property
    def header_byte(self) -> int:
        return (
            ((self.payload_ver & 0x03) << 6)
            | ((int(self.payload_type) & 0x0F) << 2)
            | (int(self.route_type) & 0x03)
        )

    def encode(self) -> bytes:
        has_transport = self.route_type in (
            MeshCoreRouteType.TRANSPORT_FLOOD,
            MeshCoreRouteType.TRANSPORT_DIRECT,
        )
        if has_transport and len(self.transport_codes) != 4:
            raise ValueError("Transport route types require exactly 4 transport_codes bytes")
        if not has_transport and self.transport_codes:
            raise ValueError("Non-transport route types must not carry transport_codes")
        if len(self.path) > 64:
            raise ValueError("MeshCore path exceeds 64 bytes")
        out = bytearray([self.header_byte])
        if has_transport:
            out.extend(self.transport_codes)
        out.append(len(self.path))
        out.extend(self.path)
        out.extend(self.payload)
        return bytes(out)

    @classmethod
    def decode(cls, raw: bytes) -> "MeshCorePacket":
        if len(raw) < 2:
            raise ValueError("MeshCore frame too short")
        hdr = raw[0]
        route_type = MeshCoreRouteType(hdr & 0x03)
        payload_type = MeshCorePayloadType((hdr >> 2) & 0x0F)
        payload_ver = (hdr >> 6) & 0x03
        pos = 1
        transport_codes = b""
        if route_type in (MeshCoreRouteType.TRANSPORT_FLOOD, MeshCoreRouteType.TRANSPORT_DIRECT):
            if len(raw) < pos + 5:
                raise ValueError("MeshCore transport frame truncated")
            transport_codes = raw[pos : pos + 4]
            pos += 4
        path_len = raw[pos]
        pos += 1
        if len(raw) < pos + path_len:
            raise ValueError("MeshCore path length exceeds frame size")
        path = raw[pos : pos + path_len]
        payload = raw[pos + path_len :]
        return cls(
            route_type=route_type,
            payload_type=payload_type,
            payload=payload,
            path=path,
            transport_codes=transport_codes,
            payload_ver=payload_ver,
        )


@dataclass(frozen=True)
class MeshCoreGroupMessage:
    """Decrypted MeshCore GRP_TXT channel message."""

    channel_hash: int
    timestamp: int
    txt_type: int
    text: str


@dataclass(frozen=True)
class MeshCoreAdvert:
    """Decoded & Ed25519-verified MeshCore ADVERT announcement."""

    pubkey: bytes
    timestamp: int
    signature: bytes
    node_type: MeshCoreNodeType
    name: str
    lat_deg: Optional[float] = None
    lon_deg: Optional[float] = None
    signature_valid: bool = False


def meshcore_encrypt_grp_txt(
    sender_name: str,
    text: str,
    channel_key: bytes = MESHCORE_PUBLIC_KEY,
    timestamp: Optional[int] = None,
    txt_type: int = 0,
) -> MeshCorePacket:
    """Build a real encrypted MeshCore FLOOD GRP_TXT frame (AES-128-ECB + 2-byte HMAC-SHA256)."""
    ts = int(time.time()) if timestamp is None else int(timestamp)
    body_text = f"{sender_name}: {text}" if sender_name else text
    plain = struct.pack("<IB", ts & 0xFFFFFFFF, txt_type & 0xFF) + body_text.encode("utf-8")
    pad_len = (16 - (len(plain) % 16)) % 16
    if pad_len:
        plain += b"\x00" * pad_len

    encryptor = Cipher(algorithms.AES(channel_key), modes.ECB()).encryptor()
    ciphertext = encryptor.update(plain) + encryptor.finalize()
    mac = hmac.new(channel_key, ciphertext, hashlib.sha256).digest()[:2]
    ch_hash = meshcore_channel_hash(channel_key)
    return MeshCorePacket(
        route_type=MeshCoreRouteType.FLOOD,
        payload_type=MeshCorePayloadType.GRP_TXT,
        payload=bytes([ch_hash]) + mac + ciphertext,
    )


def meshcore_decrypt_grp_txt(
    pkt: MeshCorePacket,
    channel_key: bytes = MESHCORE_PUBLIC_KEY,
) -> MeshCoreGroupMessage:
    """Verify 2-byte HMAC-SHA256 MAC and decrypt a MeshCore GRP_TXT frame."""
    if pkt.payload_type != MeshCorePayloadType.GRP_TXT:
        raise ValueError(f"Expected GRP_TXT payload, got {pkt.payload_type.name}")
    if len(pkt.payload) < 1 + 2 + 16 or (len(pkt.payload) - 3) % 16 != 0:
        raise ValueError("Invalid MeshCore GRP_TXT payload length")
    ch_hash = pkt.payload[0]
    expected_hash = meshcore_channel_hash(channel_key)
    if ch_hash != expected_hash:
        raise ValueError(f"Channel hash mismatch (got 0x{ch_hash:02X}, expected 0x{expected_hash:02X})")
    mac = pkt.payload[1:3]
    ciphertext = pkt.payload[3:]
    expected_mac = hmac.new(channel_key, ciphertext, hashlib.sha256).digest()[:2]
    if not hmac.compare_digest(mac, expected_mac):
        raise ValueError("MeshCore GRP_TXT HMAC verification failed")

    decryptor = Cipher(algorithms.AES(channel_key), modes.ECB()).decryptor()
    plain = decryptor.update(ciphertext) + decryptor.finalize()
    ts, txt_type = struct.unpack("<IB", plain[:5])
    text = plain[5:].rstrip(b"\x00").decode("utf-8", errors="replace")
    return MeshCoreGroupMessage(channel_hash=ch_hash, timestamp=ts, txt_type=txt_type, text=text)


def meshcore_build_advert(
    name: str,
    private_key: Optional[Ed25519PrivateKey] = None,
    node_type: MeshCoreNodeType = MeshCoreNodeType.CHAT,
    timestamp: Optional[int] = None,
    lat_deg: Optional[float] = None,
    lon_deg: Optional[float] = None,
) -> MeshCorePacket:
    """Build a real Ed25519-signed MeshCore FLOOD ADVERT packet."""
    priv = private_key or Ed25519PrivateKey.generate()
    pubkey = priv.public_key().public_bytes(
        encoding=serialization.Encoding.Raw,
        format=serialization.PublicFormat.Raw,
    )
    ts = int(time.time()) if timestamp is None else int(timestamp)
    flags = int(node_type) & 0x0F
    app_data = bytearray()
    if lat_deg is not None and lon_deg is not None:
        flags |= 0x10
    if name:
        flags |= 0x80
    app_data.append(flags)
    if flags & 0x10:
        app_data.extend(struct.pack("<ii", int(round(lat_deg * 1_000_000)), int(round(lon_deg * 1_000_000))))
    if name:
        app_data.extend(name.encode("utf-8"))

    ts_bytes = struct.pack("<I", ts & 0xFFFFFFFF)
    signature = priv.sign(pubkey + ts_bytes + bytes(app_data))
    payload = pubkey + ts_bytes + signature + bytes(app_data)
    return MeshCorePacket(
        route_type=MeshCoreRouteType.FLOOD,
        payload_type=MeshCorePayloadType.ADVERT,
        payload=payload,
    )


def meshcore_decode_advert(pkt: MeshCorePacket) -> MeshCoreAdvert:
    """Parse and cryptographically verify a MeshCore ADVERT packet."""
    if pkt.payload_type != MeshCorePayloadType.ADVERT:
        raise ValueError(f"Expected ADVERT payload, got {pkt.payload_type.name}")
    if len(pkt.payload) < 32 + 4 + 64 + 1:
        raise ValueError("MeshCore ADVERT payload truncated")
    pubkey = pkt.payload[:32]
    ts_bytes = pkt.payload[32:36]
    timestamp = struct.unpack("<I", ts_bytes)[0]
    signature = pkt.payload[36:100]
    app_data = pkt.payload[100:]

    sig_ok = False
    try:
        Ed25519PublicKey.from_public_bytes(pubkey).verify(signature, pubkey + ts_bytes + app_data)
        sig_ok = True
    except Exception:
        sig_ok = False

    flags = app_data[0]
    node_type = MeshCoreNodeType(flags & 0x0F)
    pos = 1
    lat_deg: Optional[float] = None
    lon_deg: Optional[float] = None
    if flags & 0x10 and len(app_data) >= pos + 8:
        lat_i, lon_i = struct.unpack("<ii", app_data[pos : pos + 8])
        lat_deg = lat_i / 1_000_000.0
        lon_deg = lon_i / 1_000_000.0
        pos += 8
    # Skip optional feat1/feat2 (2 bytes each) if flags bits 5/6 set
    if flags & 0x20:
        pos += 2
    if flags & 0x40:
        pos += 2
    name = app_data[pos:].decode("utf-8", errors="replace") if (flags & 0x80) and pos <= len(app_data) else ""
    return MeshCoreAdvert(
        pubkey=pubkey,
        timestamp=timestamp,
        signature=signature,
        node_type=node_type,
        name=name,
        lat_deg=lat_deg,
        lon_deg=lon_deg,
        signature_valid=sig_ok,
    )


# ---------------------------------------------------------------------------
# Meshtastic Over-The-Air Framing + Real AES-128-CTR + Data Protobuf
# ---------------------------------------------------------------------------

MESHTASTIC_BROADCAST = 0xFFFFFFFF
MESHTASTIC_DEFAULT_PSK = bytes.fromhex("d4f1bb3a20290759f0bcffabcf4e6901")  # "AQ=="
_MESHTASTIC_HDR_FMT = "<IIIBBBB"
_MESHTASTIC_HDR_SIZE = struct.calcsize(_MESHTASTIC_HDR_FMT)  # 16 bytes


def _xor_bytes(data: bytes) -> int:
    acc = 0
    for b in data:
        acc ^= b
    return acc


def meshtastic_channel_hash(channel_name: str = "LongFast", psk: bytes = MESHTASTIC_DEFAULT_PSK) -> int:
    """Compute Meshtastic 1-byte channel hash (0x08 for LongFast + default PSK AQ==)."""
    return _xor_bytes(channel_name.encode("utf-8")) ^ _xor_bytes(psk)


MESHTASTIC_LONGFAST_CHANNEL_HASH = meshtastic_channel_hash("LongFast", MESHTASTIC_DEFAULT_PSK)


class MeshtasticPortNum(IntEnum):
    UNKNOWN_APP = 0
    TEXT_MESSAGE_APP = 1
    POSITION_APP = 3
    NODEINFO_APP = 4
    ROUTING_APP = 5
    TELEMETRY_APP = 67


@dataclass(frozen=True)
class MeshtasticData:
    """Decoded Meshtastic Data protobuf message."""

    portnum: int
    payload: bytes
    want_response: bool = False


@dataclass(frozen=True)
class MeshtasticPacket:
    """Meshtastic over-the-air LoRa frame (16-byte unencrypted header + encrypted payload)."""

    to_node: int
    from_node: int
    packet_id: int
    hop_limit: int = 3
    want_ack: bool = False
    via_mqtt: bool = False
    hop_start: int = 3
    channel_hash: int = MESHTASTIC_LONGFAST_CHANNEL_HASH
    next_hop: int = 0
    relay_node: int = 0
    payload: bytes = b""

    @property
    def flags(self) -> int:
        return (
            (self.hop_limit & 0x07)
            | ((1 if self.want_ack else 0) << 3)
            | ((1 if self.via_mqtt else 0) << 4)
            | ((self.hop_start & 0x07) << 5)
        )

    def nonce(self) -> bytes:
        """Meshtastic AES-CTR 16-byte nonce: packet_id(8B LE) || from_node(4B LE) || 0(4B)."""
        return struct.pack("<QII", self.packet_id & 0xFFFFFFFF, self.from_node & 0xFFFFFFFF, 0)

    def encode(self) -> bytes:
        header = struct.pack(
            _MESHTASTIC_HDR_FMT,
            self.to_node & 0xFFFFFFFF,
            self.from_node & 0xFFFFFFFF,
            self.packet_id & 0xFFFFFFFF,
            self.flags,
            self.channel_hash & 0xFF,
            self.next_hop & 0xFF,
            self.relay_node & 0xFF,
        )
        return header + self.payload

    @classmethod
    def decode(cls, raw: bytes) -> "MeshtasticPacket":
        if len(raw) < _MESHTASTIC_HDR_SIZE:
            raise ValueError(f"Meshtastic frame too short ({len(raw)} < {_MESHTASTIC_HDR_SIZE})")
        to_node, from_node, pkt_id, flags, ch_hash, next_hop, relay_node = struct.unpack(
            _MESHTASTIC_HDR_FMT, raw[:_MESHTASTIC_HDR_SIZE]
        )
        return cls(
            to_node=to_node,
            from_node=from_node,
            packet_id=pkt_id,
            hop_limit=flags & 0x07,
            want_ack=bool((flags >> 3) & 0x01),
            via_mqtt=bool((flags >> 4) & 0x01),
            hop_start=(flags >> 5) & 0x07,
            channel_hash=ch_hash,
            next_hop=next_hop,
            relay_node=relay_node,
            payload=raw[_MESHTASTIC_HDR_SIZE:],
        )


def _encode_varint(value: int) -> bytes:
    out = bytearray()
    v = value & 0xFFFFFFFFFFFFFFFF
    while True:
        byte = v & 0x7F
        v >>= 7
        if v:
            out.append(byte | 0x80)
        else:
            out.append(byte)
            return bytes(out)


def _decode_varint(buf: bytes, pos: int) -> Tuple[int, int]:
    result = 0
    shift = 0
    while pos < len(buf):
        b = buf[pos]
        pos += 1
        result |= (b & 0x7F) << shift
        if (b & 0x80) == 0:
            return result, pos
        shift += 7
    raise ValueError("Truncated protobuf varint")


def encode_meshtastic_data(data: MeshtasticData) -> bytes:
    """Encode a Meshtastic Data protobuf (portnum=field 1, payload=field 2, want_response=field 3)."""
    out = bytearray()
    if data.portnum:
        out.append((1 << 3) | 0)
        out.extend(_encode_varint(data.portnum))
    if data.payload:
        out.append((2 << 3) | 2)
        out.extend(_encode_varint(len(data.payload)))
        out.extend(data.payload)
    if data.want_response:
        out.append((3 << 3) | 0)
        out.append(1)
    return bytes(out)


def decode_meshtastic_data(raw: bytes) -> MeshtasticData:
    """Decode a Meshtastic Data protobuf message."""
    portnum = 0
    payload = b""
    want_response = False
    pos = 0
    while pos < len(raw):
        tag, pos = _decode_varint(raw, pos)
        field_num = tag >> 3
        wire_type = tag & 0x07
        if wire_type == 0:
            val, pos = _decode_varint(raw, pos)
            if field_num == 1:
                portnum = val
            elif field_num == 3:
                want_response = bool(val)
        elif wire_type == 2:
            length, pos = _decode_varint(raw, pos)
            if pos + length > len(raw):
                raise ValueError("Truncated protobuf length-delimited field")
            chunk = raw[pos : pos + length]
            pos += length
            if field_num == 2:
                payload = chunk
        elif wire_type == 5:
            pos += 4
        elif wire_type == 1:
            pos += 8
        else:
            raise ValueError(f"Unsupported protobuf wire type {wire_type}")
    return MeshtasticData(portnum=portnum, payload=payload, want_response=want_response)


def _aes_ctr_crypt(key: bytes, nonce: bytes, data: bytes) -> bytes:
    cipher = Cipher(algorithms.AES(key), modes.CTR(nonce)).encryptor()
    return cipher.update(data) + cipher.finalize()


def meshtastic_encrypt_text(
    text: str,
    from_node: int,
    packet_id: int,
    to_node: int = MESHTASTIC_BROADCAST,
    hop_limit: int = 3,
    channel_name: str = "LongFast",
    psk: bytes = MESHTASTIC_DEFAULT_PSK,
) -> MeshtasticPacket:
    """Build a real AES-128-CTR encrypted Meshtastic TEXT_MESSAGE_APP LoRa packet."""
    proto = encode_meshtastic_data(
        MeshtasticData(portnum=int(MeshtasticPortNum.TEXT_MESSAGE_APP), payload=text.encode("utf-8"))
    )
    stub = MeshtasticPacket(
        to_node=to_node,
        from_node=from_node,
        packet_id=packet_id,
        hop_limit=hop_limit,
        hop_start=hop_limit,
        channel_hash=meshtastic_channel_hash(channel_name, psk),
    )
    encrypted = _aes_ctr_crypt(psk, stub.nonce(), proto)
    return MeshtasticPacket(
        to_node=stub.to_node,
        from_node=stub.from_node,
        packet_id=stub.packet_id,
        hop_limit=stub.hop_limit,
        hop_start=stub.hop_start,
        channel_hash=stub.channel_hash,
        payload=encrypted,
    )


def meshtastic_decrypt_data(
    pkt: MeshtasticPacket,
    psk: bytes = MESHTASTIC_DEFAULT_PSK,
) -> MeshtasticData:
    """Decrypt a Meshtastic packet payload with AES-CTR and decode the Data protobuf."""
    plaintext = _aes_ctr_crypt(psk, pkt.nonce(), pkt.payload)
    return decode_meshtastic_data(plaintext)
