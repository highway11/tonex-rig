"""Live session with the pedal over USB-MIDI."""
from __future__ import annotations

import queue
import threading
import time

import rtmidi

import codec as c

PORT = "ToneX One"
COMMIT_PAUSE = 0.010
SWITCH_TIME = 0.5       # after a part change the old slot may still be sounding this long


class PedalError(Exception):
    pass


def _spin(us: int) -> None:
    end = time.perf_counter() + us / 1e6
    while time.perf_counter() < end:
        pass


class Pedal:
    """Editor session. `level` limits what may be sent (codec.READ / LIVE / SLOT).

    The keep-alive PING also keeps the pedal's auto-save paused: any save on the pedal
    writes all 16 slots from RAM to flash, temporary ones included.
    """

    def __init__(self, level: int = c.READ):
        self.level = level
        self.playing: int | None = None      # as the pedal last reported it
        self._selected: int | None = None    # as we last asked
        self._old: tuple[int | None, float] = (None, 0.0)
        self._rx: queue.Queue[tuple[float, bytes]] = queue.Queue()
        self._tx_lock = threading.Lock()
        self._token = c.BARRIER_FIRST
        self._stop = threading.Event()
        self._last_rx = 0.0
        self.pings: list[c.Ping] = []

    def __enter__(self) -> "Pedal":
        self._in, self._out = rtmidi.MidiIn(), rtmidi.MidiOut()
        self._in.ignore_types(sysex=False, timing=True, active_sense=True)
        self._in.set_callback(self._on_rx)
        for port in (self._in, self._out):
            names = port.get_ports()
            hits = [i for i, n in enumerate(names) if PORT in n]
            if len(hits) != 1:
                raise PedalError(f"expected one '{PORT}' MIDI port, found {len(hits)}")
            port.open_port(hits[0])
        time.sleep(0.1)
        self.hello = self.request(c.hello(1), 0x65)
        if self.hello[7] != 1:
            raise PedalError("the pedal did not give us an editor session")
        self.ping()
        self._thread = threading.Thread(target=self._keep_alive, daemon=True)
        self._thread.start()
        return self

    def __exit__(self, *exc) -> None:
        self._stop.set()
        if hasattr(self, "_thread"):
            self._thread.join(2)
        self._in.close_port()
        self._out.close_port()

    def _on_rx(self, event, _data=None) -> None:
        m = bytes(event[0])
        if m[:4] != c.HEADER or m[-1] != c.END:
            return
        self._last_rx = time.perf_counter()
        if m[4] == 0x41:
            try:
                p = c.parse_ping(m)
            except c.ProtocolError:
                return
            self.playing = p.active
            self.pings.append(p)
        self._rx.put((self._last_rx, m))

    def _keep_alive(self) -> None:
        while not self._stop.wait(1.5):
            self.send(c.msg(0x01))

    def send(self, m: bytes) -> None:
        with self._tx_lock:
            c.check_allowed(m, self.level, self.sounding())
            self._out.send_message(list(m))

    def sounding(self) -> set[int]:
        """Slots that may be audible right now. A PING reply can be older than our last part
        change, so both the reported and the requested slot count."""
        if self.playing is None:
            return set()
        out = {self.playing}
        if self._selected is not None:
            out.add(self._selected)
        old, until = self._old
        if old is not None and time.perf_counter() < until:
            out.add(old)
        return out

    def select(self, slot: int) -> None:
        now = self._selected if self._selected is not None else self.playing
        self._old = (now, time.perf_counter() + SWITCH_TIME)
        self._selected = slot
        self.send(c.msg(0x27, bytes([slot])))

    def drain(self) -> None:
        while True:
            try:
                self._rx.get_nowait()
            except queue.Empty:
                return

    def wait(self, opcode: int, timeout: float = 1.5, match=None) -> bytes:
        deadline = time.perf_counter() + timeout
        while True:
            left = deadline - time.perf_counter()
            if left <= 0:
                raise PedalError(f"no 0x{opcode:02X} reply within {timeout:.1f} s")
            try:
                _, m = self._rx.get(timeout=left)
            except queue.Empty:
                continue
            if m[4] == 0x5F:
                why = {1: "unknown command", 2: "not allowed", 3: "too short", 4: "busy"}
                raise PedalError(f"pedal refused 0x{m[5]:02X}: {why.get(m[6], m[6])}")
            if m[4] == opcode and (match is None or match(m)):
                return m

    def request(self, m: bytes, opcode: int, timeout: float = 1.5, match=None) -> bytes:
        self.drain()
        self.send(m)
        return self.wait(opcode, timeout, match)

    def ping(self) -> c.Ping:
        return c.parse_ping(self.request(c.msg(0x01), 0x41))

    def barrier(self) -> None:
        """Returns once the pedal has handled everything sent so far."""
        t = self._token
        self._token = c.BARRIER_FIRST if t == 127 else t + 1
        self.request(c.barrier(t), 0x76, match=lambda m: m[5] == 5 and m[6] == t)

    # ---- reading

    def audio_stats(self) -> c.AudioStats:
        """Dropout counters. They miss the 1 ms silences the firmware pads in when its output
        buffer runs low, so zero does not mean clean. Reading them stalls the pedal ~12 ms, an audible blip, so never
        while someone plays. Two reads count ~584 underruns of their own (500-590 seen)."""
        return c.parse_audio_stats(self.request(c.msg(0x02), 0x43))

    def read_state(self, slot: int) -> c.SlotState | None:
        return c.SlotState.parse(self.request(c.msg(0x25, bytes([slot])), 0x63,
                                              match=lambda m: m[5] == slot))

    def asset_info(self, slot: int) -> list[c.AssetInfo]:
        return c.parse_asset_info(self.request(c.msg(0x55, bytes([slot])), 0x1E,
                                               match=lambda m: m[5] == slot))[1]

    def read_assets(self, slot: int) -> dict[int, c.Asset]:
        out = {}
        for i in self.asset_info(slot):
            if not i.present:
                continue
            data = bytearray()
            while len(data) < i.length:
                n, off = min(256, i.length - len(data)), len(data)
                data += c.parse_asset_read(
                    self.request(c.asset_read(slot, i.kind, off, n), 0x1F), slot, i.kind, off, n)
            out[i.kind] = c.Asset(i.kind, i.name, i.scale, bytes(data))
        return out

    def type_memory(self, slot: int) -> bytes:
        """Settings the pedal remembers for effect types a block had before."""
        m = self.request(c.msg(0x19, bytes([slot])), 0x1B, match=lambda m: m[5] == slot)
        out = m[8:-1]
        while m[7]:
            m = self.wait(0x1B)
            out += m[8:-1]
        return out

    # ---- writing (never the playing slot: codec.check_allowed)

    # The *_steps generators yield every few ms, so a caller can handle a button press
    # in between instead of waiting for a whole preset.

    def upload_steps(self, slot: int, a: c.Asset):
        u = c.upload(slot, a)
        self.request(u.begin, u.begin_ack, match=lambda m: m[5] == slot)
        for i, chunk in enumerate(u.chunks):
            self.send(chunk)
            _spin(u.pace_us)
            if i % 8 == 7:
                self.barrier()
                yield
        # The commit holds the pedal up for a moment. Measured with a dual-amp preset playing
        # (80% CPU): straight after the chunks it can cost ~0.2 ms of audio, after 5 ms nothing.
        self.barrier()
        time.sleep(COMMIT_PAUSE)
        r = self.request(u.commit, u.commit_ack, match=lambda m: m[5] == slot)
        if r[u.status_at] != 0:
            raise PedalError(f"pedal rejected {c.KINDS[a.kind]} for slot {slot + 1}")
        yield

    def write_steps(self, slot: int, st: c.SlotState, assets: dict[int, c.Asset]):
        """Make `slot` exactly this preset, clearing captures it should not have."""
        have = {i.kind for i in self.asset_info(slot) if i.present}
        for kind in (1, 2, 3):
            if kind in have and kind not in assets:
                self.request(*c.clear_asset(slot, kind), match=lambda m: m[5] == slot)
        # A long IR uses the slot's Cab 2 space, so Cab 1 goes before Cab 2.
        for kind in sorted(assets):
            yield from self.upload_steps(slot, assets[kind])
        fw = self.pings[-1].fw                    # with what the pedal keeps, or the slot keeps the last preset's
        if fw >= (1, 3, 77):
            st = st.with_81()
        elif fw >= (1, 3, 73):
            st = st.with_73().without_81()
        elif fw >= (1, 3, 61):
            st = st.with_extras().without_73()
        else:
            st = st.without_extras()
        for m, ack in st.write_messages(slot):
            r = self.request(m, ack)
            if ack == 0x75 and r[6] != 0:
                raise PedalError(f"pedal rejected the settings for slot {slot + 1}")
        yield

    def write_preset(self, slot: int, st: c.SlotState, assets: dict[int, c.Asset]) -> None:
        for _ in self.write_steps(slot, st, assets):
            pass

    def live_state(self) -> bytes:
        return self.request(c.msg(0x33), 0x73)[5:-1]
