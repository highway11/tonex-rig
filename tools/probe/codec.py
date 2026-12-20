"""OpenRig SysEx codec for the ToneX One (OpenRig v1.4.96 = pedal firmware 1.3.60,
OpenRig v1.5.11 = 1.3.68, which keeps three more records per preset, OpenRig v1.5.15 = 1.3.73,
which adds the reverb extras and each Dynamic EQ block's own bands, and OpenRig v1.5.20-rc.1 =
1.3.81, which adds each graphic or parametric EQ block's own bands).

No I/O here: bytes in, bytes out. `check_allowed` is the safety gate: the session
passes every outgoing message through it, so a command that writes flash or touches
firmware cannot leave this tool, whatever the caller does.
"""
from __future__ import annotations

import struct
import zlib
from dataclasses import dataclass, field

HEADER = bytes([0xF0, 0x7D, 0x4E, 0x32])
END = 0xF7
MAX_TO_PEDAL = 320

SLOTS = 16
BLOCKS = 14
NAM_BYTES = 1871 * 4
IR_SAMPLES = 1024
IR_LONG_SAMPLES = 2048
CHUNK_RAW = 168
BARRIER_FIRST = 100

BLOCK_NAMES = ["Gate", "Comp", "Drive", "Amp1", "Amp2", "EQ", "Mod1", "Delay",
               "Reverb", "Pitch", "Filter", "Mod2", "Cab1", "Cab2"]
KINDS = ["NAM1", "NAM2", "Cab1", "Cab2"]


class ProtocolError(Exception):
    pass


class NotAllowed(Exception):
    """The message is not on the allowlist for the current access level."""


# ---------------------------------------------------------------- 7-bit packing

def pack7(raw: bytes) -> bytes:
    out = bytearray()
    for i in range(0, len(raw), 7):
        grp = raw[i:i + 7]
        out.append(sum(1 << k for k, b in enumerate(grp) if b & 0x80))
        out.extend(b & 0x7F for b in grp)
    return bytes(out)


def unpack7(data: bytes) -> bytes:
    out = bytearray()
    for i in range(0, len(data), 8):
        msbs = data[i]
        for k, b in enumerate(data[i + 1:i + 8]):
            out.append(b | (((msbs >> k) & 1) << 7))
    return bytes(out)


def hi_lo(v: int) -> bytes:
    if not 0 <= v < 1 << 14:
        raise ValueError(f"{v} does not fit in 14 bits")
    return bytes([v >> 7, v & 0x7F])


def msg(cmd: int, payload: bytes = b"") -> bytes:
    m = HEADER + bytes([cmd]) + bytes(payload) + bytes([END])
    if any(b > 0x7F for b in m[1:-1]):
        raise ValueError("payload byte above 0x7F")
    if len(m) > MAX_TO_PEDAL:
        raise ValueError(f"{len(m)} bytes is more than the pedal accepts ({MAX_TO_PEDAL})")
    return m


def wire_name(name: bytes | str, limit: int = 23) -> bytes:
    raw = name.encode("ascii", "replace") if isinstance(name, str) else bytes(name)
    return bytes(b & 0x7F for b in raw[:limit])


# ---------------------------------------------------------------- safety gate

READ, LIVE, SLOT = 0, 1, 2          # access levels, each includes the ones before

_READ_CMDS = {0x01, 0x19, 0x22, 0x25, 0x28, 0x2A, 0x2C, 0x2D, 0x33, 0x4C, 0x55, 0x56,
              0x58, 0x5A, 0x5C}     # 1.3.68: Dynamic EQ, NAM calibration, EQ cuts
_LIVE_CMDS = {0x18, 0x27, 0x30, 0x31}
_SLOT_CMDS = {0x10, 0x11, 0x13, 0x14, 0x15, 0x17, 0x35}
# 1.3.68, with their payload lengths. They only change RAM (dsp_set_dyneq, dsp_set_nam_cal,
# dsp_set_eq_cut_block in OpenRig's dsp.c). 1.3.73: 0x57 may name a block (34).
_SLOT_68_CMDS = {0x57: (33, 34), 0x59: (10,), 0x5B: (5,)}
# Same payload, but slot 0x7F would mean "the live preset".
_SLOT_OR_LIVE_CMDS = {0x3B, 0x3C, 0x3F, 0x4B}
# SET_PARAM ids known not to write flash: 18 volume, 23 volume follows knob.
_PARAMS = {18, 23}


def check_allowed(m: bytes, level: int, sounding: set[int]) -> None:
    """Raise NotAllowed unless `m` is a message this tool may send.

    Anything unknown is refused. Slot writes are refused for every slot in `sounding`
    (during a part change that is both the old and the new one), and while it is empty,
    because then we don't know what is playing.
    """
    if len(m) < 6 or m[:4] != HEADER or m[-1] != END or any(b > 0x7F for b in m[1:-1]):
        raise NotAllowed("not a well-formed OpenRig message")
    if len(m) > MAX_TO_PEDAL:
        raise NotAllowed("too long for the pedal")
    cmd, p = m[4], m[5:-1]

    if cmd in _READ_CMDS:
        return
    if cmd in (0x02, 0x51):              # audio counters; 0x51 with an argument changes USB mode
        if not p:
            return
        raise NotAllowed(f"0x{cmd:02X} is only allowed without arguments")
    if cmd == 0x36:                      # only sub 5 (read entry) is harmless
        if len(p) == 2 and p[0] == 5:
            return
        raise NotAllowed("0x36 is only allowed as a read (sub 5)")

    need = None
    slot = None
    if cmd in _LIVE_CMDS:
        need = LIVE
    elif cmd == 0x26:
        if len(p) != 2 or p[0] not in _PARAMS:
            raise NotAllowed("SET_PARAM id not on the allowlist")
        need = LIVE
    elif cmd in _SLOT_CMDS:
        need, slot = SLOT, p[0] if p else None
    elif cmd in _SLOT_68_CMDS:
        if len(p) not in _SLOT_68_CMDS[cmd] or (len(p) == 34 and p[33] >= BLOCKS):
            raise NotAllowed(f"0x{cmd:02X} with a payload of the wrong length")
        need, slot = SLOT, p[0]
    elif cmd in (0x12, 0x16):            # commits: silent flag required
        if not p or not p[0] & 0x40:
            raise NotAllowed("commit without the silent flag")
        need, slot = SLOT, p[0] & 0x3F
    elif cmd in _SLOT_OR_LIVE_CMDS:
        if cmd == 0x3B and len(p) > 35 and (len(p) != 36 or p[35] not in EQ_BLOCKS):   # 1.3.77: one block's
            raise NotAllowed("0x3B for something that isn't an effect block")
        need, slot = SLOT, p[0] if p else None
    elif cmd == 0x4F:                    # ops 0 and 1 write flash later
        if len(p) != 2 + BLOCKS or p[0] != 3:
            raise NotAllowed("0x4F is only allowed as op 3 (beat divisions)")
        need, slot = SLOT, p[1]
    if need is None:
        raise NotAllowed(f"command 0x{cmd:02X} is not on the allowlist")
    if level < need:
        raise NotAllowed(f"command 0x{cmd:02X} needs a higher access level")
    if need == SLOT:
        if slot is None or slot >= SLOTS:
            raise NotAllowed("bad slot")
        if not sounding:
            raise NotAllowed("playing slot unknown")
        if slot in sounding:
            raise NotAllowed(f"slot {slot + 1} is playing")


# ---------------------------------------------------------------- simple messages

def hello(role: int = 1, name: str = "tonex-probe") -> bytes:
    n = wire_name(name)
    return msg(0x28, bytes([1, 0, role, 0, len(n)]) + n)


def barrier(token: int) -> bytes:
    return msg(0x36, bytes([5, token]))


@dataclass
class Ping:
    fw: tuple[int, int, int]
    slots: int
    active: int
    cpu: int
    filled: list[int]
    from_flash: bool


def parse_ping(m: bytes) -> Ping:
    # 24 bytes up to 1.3.73; later ones add to the end: the board and the chip's number (1.3.75: 43),
    # its temperature (1.3.81: 44), the high bits of the preset playing (1.4.0: 45), which can be 16 or more.
    if len(m) < 24 or m[4] != 0x41:
        raise ProtocolError(f"unexpected PING reply, {len(m)} bytes")
    mask = m[10] | m[11] << 7 | m[12] << 14
    active = m[8] | (m[43] << 7 if len(m) >= 45 else 0)
    return Ping((m[5], m[6], m[21]), m[7], active, m[9],
                [s for s in range(SLOTS) if mask >> s & 1], m[22] == 1)


@dataclass
class AudioStats:
    frames: int
    overruns: int                        # input samples lost
    underruns: int                       # output samples missing: an audible dropout

    def since(self, o: "AudioStats") -> "AudioStats":
        d = lambda a, b: (a - b) & 0xFFFFFFFF
        return AudioStats(d(self.frames, o.frames), d(self.overruns, o.overruns),
                          d(self.underruns, o.underruns))


def parse_audio_stats(m: bytes) -> AudioStats:
    if m[4] != 0x43:
        raise ProtocolError("not an audio-stats reply")
    words = [int("".join(f"{b:X}" for b in m[6 + i * 8:14 + i * 8]), 16) for i in range(11)]
    return AudioStats(words[4], words[5], words[6])


# ---------------------------------------------------------------- stored preset state

# SLOT_GET_STATE reply (0x63) after the opcode, in wire order.
_LAYOUT = [("slot", 1), ("nam1_ready", 1), ("nam2_ready", 1), ("num_blocks", 1),
           ("order", BLOCKS), ("fx", BLOCKS * 6), ("lanes", BLOCKS), ("split", 9),
           ("cab1_ready", 1), ("cab2_ready", 1), ("mics", 24), ("eq_ext", 32),
           ("knob_map", 12), ("eq_cut", 2), ("cab1_long", 1), ("knob_main", 4),
           ("fx_tone", 5), ("mtap_stored", 1), ("mtap", 44), ("tempo_div", BLOCKS),
           ("bpm_x10", 2), ("scalars", 7)]
STATE_LEN = sum(n for _, n in _LAYOUT)
# 1.3.68 (OpenRig v1.5.11) adds these before the scalars (send_slot_state in OpenRig's main.c).
EXTRA_LAYOUT = [("dyneq", 32), ("nam_cal", 9), ("eq_cuts", 12), ("dly_duck", 1), ("frz_motion", 1)]
_LAYOUT_68 = _LAYOUT[:-1] + EXTRA_LAYOUT + [_LAYOUT[-1]]
STATE_LEN_68 = sum(n for _, n in _LAYOUT_68)
EXTRA_FIELDS = [n for n, _ in EXTRA_LAYOUT]
# 1.3.73 (OpenRig v1.5.15) adds after those the reverb extras (1.3.71: bits 0-1 the Shimmer Plate's
# interval) and each Dynamic EQ block's own bands: <count> count x (<block> <32 bytes>).
STATE_LEN_73 = STATE_LEN_68 + 2               # with no Dynamic EQ block; 33 more for each
EXTRA_FIELDS_73 = ["rev_ext", "dyneq_blocks"]
# 1.3.77 (checked: 1.3.81, OpenRig v1.5.20-rc.1) adds after those each band EQ block's own bands, in
# the same form: <count> count x (<block> <32 bytes like eq_ext>).
STATE_LEN_81 = STATE_LEN_73 + 1               # with neither; 33 more for each Dynamic or band EQ block
EXTRA_FIELDS_81 = ["eq_blocks"]


def _layout_73(dyneq_blocks: int) -> list[tuple[str, int]]:
    return _LAYOUT_68[:-1] + [("rev_ext", 1), ("dyneq_blocks", 1 + 33 * dyneq_blocks)] + [_LAYOUT[-1]]


def _layout_81(dyneq_blocks: int, eq_blocks: int) -> list[tuple[str, int]]:
    return _layout_73(dyneq_blocks)[:-1] + [("eq_blocks", 1 + 33 * eq_blocks)] + [_LAYOUT[-1]]


def layout(st: "SlotState") -> list[tuple[str, int]]:
    """The wire order of this state's fields."""
    if st.has_81:
        return _layout_81(st["dyneq_blocks"][0], st["eq_blocks"][0])
    if st.has_73:
        return _layout_73(st["dyneq_blocks"][0])
    return _LAYOUT_68 if st.has_extras else _LAYOUT
# What an empty slot holds on 1.3.68: dyneq_cfg_default, nam_cal_default (0.0 dB is 240 in two
# 7-bit bytes), eq_cut_ext_default, ducking off, default Motion.
EXTRAS_NEUTRAL = {
    "dyneq": bytes([31, 36, 64, 48, 97, 50, 61, 29, 65, 91, 64, 53, 70, 60, 49, 20,
                    98, 52, 64, 51, 78, 33, 44, 12, 46, 43, 64, 53, 80, 55, 57, 28]),
    "nam_cal": bytes([0] + [240 >> 7, 240 & 0x7F] * 4),
    "eq_cuts": bytes([0x7F, 0, 127, 0] * 3),
    "dly_duck": b"\0",
    "frz_motion": b"\0",
}
# Blocks whose EQ cuts 0x5B keeps apart: every assignable one but the first EQ (5).
EQ_CUT_BLOCKS = [0, 1, 2, 6, 7, 8, 9, 10, 11]
EQ_BLOCKS = sorted(EQ_CUT_BLOCKS + [5])        # every assignable block
# What a preset is made of: everything except the slot number, flags that only say which
# captures are loaded, and the pedal-wide BPM.
STATE_FIELDS = ["order", "fx", "lanes", "split", "mics", "eq_ext", "knob_map", "eq_cut",
                "knob_main", "fx_tone", "mtap", "tempo_div", "scalars"]


@dataclass
class SlotState:
    parts: dict[str, bytes]

    @classmethod
    def parse(cls, m: bytes) -> "SlotState | None":
        """None for an empty slot. Any other length means settings we don't know."""
        if m[4] != 0x63:
            raise ProtocolError("not a stored-preset reply")
        body = m[5:-1]
        if len(body) == 1:
            return None
        extra, at = len(body) - STATE_LEN_73, STATE_LEN_68 - 6         # the 1.3.73 block count
        if len(body) == STATE_LEN:
            lay = _LAYOUT
        elif len(body) == STATE_LEN_68:
            lay = _LAYOUT_68
        elif extra >= 0 and extra % 33 == 0 and body[at] == extra // 33 <= 10:
            lay = _layout_73(extra // 33)
        elif (n := cls._blocks_81(body)) is not None:
            lay = _layout_81(*n)
        else:
            raise ProtocolError(f"stored preset is {len(body)} bytes, expected {STATE_LEN}, {STATE_LEN_68} "
                                f"or {STATE_LEN_73} or {STATE_LEN_81} + 33 x n: this firmware has settings this tool doesn't know")
        parts, i = {}, 0
        for name, n in lay:
            parts[name] = body[i:i + n]
            i += n
        if parts["num_blocks"][0] != BLOCKS:
            raise ProtocolError("unexpected number of blocks")
        return cls(parts)

    @staticmethod
    def _blocks_81(body: bytes) -> "tuple[int, int] | None":
        """How many Dynamic EQ and band EQ blocks a 1.3.81 reply lists; None: it isn't one."""
        at = STATE_LEN_68 - 6
        if len(body) < STATE_LEN_81 or body[at] > 10:
            return None
        eq = at + 1 + 33 * body[at]
        if eq >= len(body) or body[eq] > 10 or eq + 1 + 33 * body[eq] + 7 != len(body):
            return None
        return body[at], body[eq]

    def __getitem__(self, k: str) -> bytes:
        return self.parts[k]

    def block(self, b: int) -> bytes:
        return self["fx"][b * 6:b * 6 + 6]

    def with_block(self, b: int, rec: bytes) -> "SlotState":
        fx = bytearray(self["fx"])
        fx[b * 6:b * 6 + 6] = bytes(rec)
        return self.replace(fx=bytes(fx))

    def replace(self, **kw: bytes) -> "SlotState":
        for k, v in kw.items():
            if k in ("dyneq_blocks", "eq_blocks") and (len(v) - 1) == 33 * v[0]:
                continue
            if len(v) != len(self.parts[k]):
                raise ValueError(f"{k}: wrong length")
        return SlotState({**self.parts, **kw})

    @property
    def has_extras(self) -> bool:
        """Read from (or meant for) firmware 1.3.68."""
        return "dyneq" in self.parts

    def with_extras(self) -> "SlotState":
        """For 1.3.68: what a preset read from 1.3.60 is there, with an empty slot's extra records."""
        return self if self.has_extras else SlotState({**self.parts, **EXTRAS_NEUTRAL})

    def without_extras(self) -> "SlotState":
        return SlotState({k: v for k, v in self.parts.items() if k not in EXTRA_FIELDS + EXTRA_FIELDS_73 + EXTRA_FIELDS_81})

    @property
    def has_73(self) -> bool:
        """Read from (or meant for) firmware 1.3.73."""
        return "rev_ext" in self.parts

    def dyneq_blocks(self) -> list[int]:
        """Blocks that run a Dynamic EQ (category 15, type 0; amps and cabs use the model byte differently)."""
        return [b for b in range(BLOCKS) if b not in (3, 4, 12, 13) and self.block(b)[1] & 0x7F == 15 << 3]

    def with_73(self) -> "SlotState":
        """For 1.3.73: the default interval, and each Dynamic EQ block on the preset's bands, as the
        pedal lists a preset none of whose blocks has bands of its own."""
        if self.has_73:
            return self
        x = self.with_extras()
        own = bytes([len(x.dyneq_blocks())]) + b"".join(bytes([b]) + x["dyneq"] for b in x.dyneq_blocks())
        return SlotState({**x.parts, "rev_ext": b"\0", "dyneq_blocks": own})

    def without_73(self) -> "SlotState":
        return SlotState({k: v for k, v in self.parts.items() if k not in EXTRA_FIELDS_73 + EXTRA_FIELDS_81})

    @property
    def has_81(self) -> bool:
        """Read from (or meant for) firmware 1.3.77 or later."""
        return "eq_blocks" in self.parts

    def eq_blocks(self) -> list[int]:
        """Blocks that run a graphic or parametric EQ, the ones with bands (dsp_block_is_multiband_eq)."""
        def cat(b: int) -> int:
            return (self.block(b)[1] >> 3) & 15
        return [b for b in EQ_BLOCKS if (cat(b) == 4 or (cat(b) == 0 and b == 5)) and self.block(b)[1] & 7 >= 4]

    def with_81(self) -> "SlotState":
        """For 1.3.81: each band EQ block on the preset's bands, as the pedal lists a preset none of whose
        blocks has bands of its own."""
        if self.has_81:
            return self
        x = self.with_73()
        own = bytes([len(x.eq_blocks())]) + b"".join(bytes([b]) + x["eq_ext"] for b in x.eq_blocks())
        return SlotState({**x.parts, "eq_blocks": own})

    def without_81(self) -> "SlotState":
        return SlotState({k: v for k, v in self.parts.items() if k not in EXTRA_FIELDS_81})

    def differences(self, other: "SlotState") -> list[str]:
        both = self.has_extras and other.has_extras
        both73 = self.has_73 and other.has_73
        both81 = self.has_81 and other.has_81
        return [f for f in STATE_FIELDS + (EXTRA_FIELDS if both else []) + (EXTRA_FIELDS_73 if both73 else [])
                + (EXTRA_FIELDS_81 if both81 else [])
                if self[f] != other[f]]

    def write_messages(self, slot: int) -> list[tuple[bytes, int]]:
        """Messages that store this state in `slot`, each with the opcode that answers it.
        A state with the 1.3.68 records also sets those, so only send it to 1.3.68 or later; one
        with the 1.3.73 ones (the interval, each Dynamic EQ block's bands) only to 1.3.73 or later; one
        with each band EQ block's bands only to 1.3.77 or later."""
        s = bytes([slot])
        sc = self["scalars"]
        tone = self["fx_tone"] + (self["dly_duck"] + self["frz_motion"] if self.has_extras else b"")
        tone += self["rev_ext"] if self.has_73 else b""
        out = [
            (msg(0x35, s + sc + self["order"] + self["fx"] + self["lanes"] + self["split"]
                 + self["mics"]), 0x75),
            (msg(0x3B, s + self["eq_ext"] + self["eq_cut"]), 0x7B),
            (msg(0x3C, s + self["knob_map"] + self["knob_main"]), 0x7C),
            (msg(0x3F, s + tone), 0x7F),
        ]
        # Free both multi-tap units first: the pedal moves a block that is already on the
        # other unit, so writing them one after the other could erase the first.
        off = bytes([0x7F, 0]) + bytes(20)
        units = [self["mtap"][:22], self["mtap"][22:]]
        for u in (0, 1):
            out.append((msg(0x4B, s + bytes([u]) + off), 0x64))
        for u in (0, 1):
            out.append((msg(0x4B, s + bytes([u]) + units[u]), 0x64))
        out.append((msg(0x4F, bytes([3, slot]) + self["tempo_div"]), 0x73))
        if self.has_extras:
            out.append((msg(0x57, s + self["dyneq"]), 0x4C))
            out.append((msg(0x59, s + self["nam_cal"]), 0x4D))
            # Clear every block's own cuts, then set the ones this preset has, in its order.
            out += [(clear_eq_cut(slot, b), 0x4E) for b in EQ_CUT_BLOCKS]
            cuts = self["eq_cuts"]
            for i in range(0, 12, 4):
                if cuts[i] not in (0x7F, 5):          # the first EQ's cuts are in eq_cut
                    out.append((msg(0x5B, s + cuts[i:i + 4]), 0x4E))
        if self.has_73:                               # after 0x57 without a block, which drops them
            own = self["dyneq_blocks"]
            for i in range(own[0]):
                e = own[1 + i * 33:34 + i * 33]
                out.append((msg(0x57, s + e[1:] + e[:1]), 0x4C))
        if self.has_81:                               # after 0x3B without a block, likewise
            own = self["eq_blocks"]
            for i in range(own[0]):
                e = own[1 + i * 33:34 + i * 33]
                out.append((msg(0x3B, s + e[1:] + self["eq_cut"] + e[:1]), 0x7B))
        return out


def clear_eq_cut(slot: int, block: int) -> bytes:
    """1.3.68: no Low/High Cut of its own for this EQ block (not the first EQ, block 5)."""
    return msg(0x5B, bytes([slot, block, 0, 127, 0]))


# ---------------------------------------------------------------- captures and IRs

@dataclass
class Asset:
    kind: int
    name: bytes = b""
    scale: bytes = bytes(4)             # float32 as stored, so it round-trips exactly
    data: bytes = b""

    @property
    def long_ir(self) -> bool:
        return self.kind == 2 and len(self.data) == IR_LONG_SAMPLES * 2

    def same(self, other: "Asset | None") -> bool:
        return (other is not None and self.data == other.data and self.name == other.name
                and (self.kind < 2 or self.scale == other.scale))


@dataclass
class AssetInfo:
    kind: int
    present: bool
    long_ir: bool
    length: int
    scale: bytes
    name: bytes


def parse_asset_info(m: bytes) -> tuple[int, list[AssetInfo]]:
    if m[4] != 0x1E:
        raise ProtocolError("not an asset-info reply")
    p, i, out = m[5:-1], 1, []
    for kind in range(4):
        flags, length = p[i], p[i + 1] << 7 | p[i + 2]
        scale = unpack7(p[i + 3:i + 8])
        n = p[i + 8]
        out.append(AssetInfo(kind, bool(flags & 1), bool(flags & 2), length, scale,
                             p[i + 9:i + 9 + n]))
        i += 9 + n
    if i != len(p):
        raise ProtocolError("asset-info reply has an unexpected length")
    return p[0], out


def asset_read(slot: int, kind: int, off: int, n: int) -> bytes:
    return msg(0x56, bytes([slot, kind]) + hi_lo(off) + hi_lo(n))


def parse_asset_read(m: bytes, slot: int, kind: int, off: int, n: int) -> bytes:
    if m[4] != 0x1F:
        raise ProtocolError("not an asset-read reply")
    if m[5] != 0:
        raise ProtocolError(f"pedal refused to read slot {slot + 1} {KINDS[kind]} at {off}")
    if m[6:12] != bytes([slot, kind]) + hi_lo(off) + hi_lo(n):
        raise ProtocolError("reply is for a different part of the capture")
    raw = unpack7(m[12:-1])
    if len(raw) != n + 4:
        raise ProtocolError("wrong amount of data")
    data, crc = raw[:n], struct.unpack("<I", raw[n:])[0]
    if zlib.crc32(data) != crc:
        raise ProtocolError("checksum mismatch")
    return data


@dataclass
class Upload:
    begin: bytes
    chunks: list[bytes]
    commit: bytes
    begin_ack: int = 0
    commit_ack: int = 0
    pace_us: int = 450
    status_at: int = field(default=6)   # index of the status byte in the commit reply


def upload(slot: int, a: Asset) -> Upload:
    """Silent upload of a capture or IR into `slot`."""
    if a.kind < 2:
        if len(a.data) != NAM_BYTES:
            raise ValueError("not an A2-Lite capture")
        begin = msg(0x13, bytes([slot, a.kind]) + wire_name(a.name))
        blob, commit = a.data, msg(0x12, bytes([slot | 0x40]))
        acks = (0x50, 0x52, 450, 6)
    else:
        if len(a.data) not in (IR_SAMPLES * 2, IR_LONG_SAMPLES * 2):
            raise ValueError("IR has an unexpected length")
        if a.kind == 3 and len(a.data) != IR_SAMPLES * 2:
            raise ValueError("Cab 2 can't hold a long IR")
        unit = 2 if a.long_ir else a.kind - 2
        begin = msg(0x15, bytes([slot, unit]) + wire_name(a.name, 22 if a.long_ir else 23))
        blob, commit = a.scale + a.data, msg(0x16, bytes([slot | 0x40, unit]))
        acks = (0x55, 0x56, 350, 7)
    chunks = [msg(0x11, bytes([slot]) + hi_lo(o) + pack7(blob[o:o + CHUNK_RAW]))
              for o in range(0, len(blob), CHUNK_RAW)]
    return Upload(begin, chunks, commit, *acks)


def clear_asset(slot: int, kind: int) -> tuple[bytes, int]:
    if kind == 1:
        return msg(0x14, bytes([slot])), 0x54
    if kind in (2, 3):
        return msg(0x17, bytes([slot, kind - 2])), 0x57
    raise ValueError("the first amp capture can't be cleared, only replaced")
