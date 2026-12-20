import os
import struct
import zlib

import pytest

import codec as c


def state_reply(slot=3, seed=1):
    body = bytearray((i * 7 + seed) % 100 for i in range(c.STATE_LEN))
    body[0], body[3] = slot, 14
    return c.HEADER + b"\x63" + bytes(body) + b"\xf7"


def m(*b):
    return c.HEADER + bytes(b) + b"\xf7"


@pytest.mark.parametrize("n", [0, 1, 6, 7, 8, 13, 14, 168, 260])
def test_pack7_round_trip(n):
    raw = os.urandom(n)
    packed = c.pack7(raw)
    assert all(b < 0x80 for b in packed)
    assert c.unpack7(packed) == raw


def test_pack7_bytes_match_firmware_order():
    assert c.pack7(bytes([0x80, 0x01, 0xFF])) == bytes([0b101, 0x00, 0x01, 0x7F])


def test_state_length_is_what_the_firmware_sends():
    assert c.STATE_LEN == 275


def test_state_rejects_unknown_length():
    r = state_reply()
    with pytest.raises(c.ProtocolError, match="doesn't know"):
        c.SlotState.parse(r[:-1] + b"\x00\xf7")


def test_empty_slot():
    assert c.SlotState.parse(m(0x63, 5)) is None


def test_every_state_field_is_written_back():
    """A changed byte in any preset field must change what we send."""
    base = c.SlotState.parse(state_reply())
    sent = [x for x, _ in base.write_messages(4)]
    for f in c.STATE_FIELDS:
        for i in range(len(base[f])):
            v = bytearray(base[f])
            v[i] ^= 1
            assert [x for x, _ in base.replace(**{f: bytes(v)}).write_messages(4)] != sent, (f, i)


def test_layout_fields_are_either_carried_or_known_exceptions():
    skipped = {n for n, _ in c._LAYOUT} - set(c.STATE_FIELDS)
    assert skipped == {"slot", "nam1_ready", "nam2_ready", "num_blocks", "cab1_ready",
                       "cab2_ready", "cab1_long", "mtap_stored", "bpm_x10"}


@pytest.mark.parametrize("kind,size,n", [(0, 7484, 45), (1, 7484, 45), (2, 2048, 13),
                                         (2, 4096, 25), (3, 2048, 13)])
def test_upload_reassembles(kind, size, n):
    a = c.Asset(kind, b"My Amp", struct.pack("<f", 0.25), os.urandom(size))
    u = c.upload(6, a)
    buf = bytearray()
    for ch in u.chunks:
        assert len(ch) <= c.MAX_TO_PEDAL and ch[5] == 6
        assert ch[6] << 7 | ch[7] == len(buf)
        buf += c.unpack7(ch[8:-1])
    assert bytes(buf) == (a.data if kind < 2 else a.scale + a.data)
    assert len(u.chunks) == n
    assert u.commit[5] == 6 | 0x40


def test_asset_read_checks_crc():
    data = os.urandom(256)
    ok = data + struct.pack("<I", zlib.crc32(data))
    head = bytes([0x1F, 0, 2, 0]) + c.hi_lo(512) + c.hi_lo(256)
    good = c.HEADER + head + c.pack7(ok) + b"\xf7"
    assert c.parse_asset_read(good, 2, 0, 512, 256) == data
    bad = c.HEADER + head + c.pack7(bytes([ok[0] ^ 1]) + ok[1:]) + b"\xf7"
    with pytest.raises(c.ProtocolError, match="checksum"):
        c.parse_asset_read(bad, 2, 0, 512, 256)
    with pytest.raises(c.ProtocolError, match="different part"):
        c.parse_asset_read(good, 2, 0, 256, 256)


# ---- the safety gate

ALLOWED_CMDS = {0x01, 0x02, 0x51, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x22, 0x25,
                0x26, 0x27, 0x28, 0x2A, 0x2C, 0x2D, 0x30, 0x31, 0x33, 0x35, 0x36, 0x3B, 0x3C,
                0x3F, 0x4B, 0x4C, 0x4F, 0x55, 0x56,
                0x57, 0x58, 0x59, 0x5A, 0x5B, 0x5C}          # 1.3.68


def permitted(msg_, level=c.SLOT, playing=0):
    try:
        c.check_allowed(msg_, level, set() if playing is None else {playing})
        return True
    except c.NotAllowed:
        return False


def test_no_other_command_gets_through_with_any_short_payload():
    for cmd in set(range(128)) - ALLOWED_CMDS:
        for a in range(128):
            assert not permitted(m(cmd, a)) and not permitted(m(cmd, a, 1, 2, 3))
        assert not permitted(m(cmd))


@pytest.mark.parametrize("cmd", [0x20, 0x23, 0x24, 0x2B, 0x3D, 0x45, 0x46, 0x47, 0x48, 0x4D,
                                 0x54, 0x7F])
def test_flash_and_firmware_commands_refused(cmd):
    assert not permitted(m(cmd, 1, 0, 0))


def test_sub_commands_that_write_flash_refused():
    for sub in (0, 1, 2, 3, 4, 6, 7, 11):          # firmware masks the sub with 7: 11 = 3
        assert not permitted(m(0x36, sub, 100))
    assert permitted(c.barrier(100))
    assert not permitted(m(0x4F, 0, 9, 48))        # set BPM
    assert not permitted(m(0x4F, 1))               # tap
    assert {p for p in range(128) if permitted(m(0x26, p, 64))} == {18, 23}


def test_slot_writes_never_hit_the_playing_slot():
    s = c.SlotState.parse(state_reply())
    a = c.Asset(0, b"x", data=bytes(c.NAM_BYTES))
    u = c.upload(5, a)
    for x in [y for y, _ in s.write_messages(5)] + [u.begin, u.chunks[0], u.commit]:
        assert permitted(x, c.SLOT, 4)
        assert not permitted(x, c.SLOT, 5)
        assert not permitted(x, c.SLOT, None)
        assert not permitted(x, c.READ, 4)
        assert not permitted(x, c.LIVE, 4)


def test_commit_must_be_silent_and_live_target_refused():
    assert not permitted(m(0x12, 5))
    assert not permitted(m(0x16, 5, 0))
    for cmd in (0x3B, 0x3C, 0x3F, 0x4B):
        assert not permitted(m(cmd, 0x7F, 0))


def test_read_level_only_reads():
    assert permitted(m(0x25, 3), c.READ, None)
    assert not permitted(m(0x27, 3), c.READ, 0)
    assert not permitted(m(0x30, 7, 2, 10), c.READ, 0)


def test_audio_counters_only_without_arguments():
    for cmd in (0x02, 0x51):
        assert permitted(m(cmd), c.READ, None)
        assert not any(permitted(m(cmd, a)) for a in range(128))


def test_old_and_new_slot_both_protected_during_a_part_change():
    x = m(0x3F, 5, 0, 127, 0, 127, 0)
    for sounding, ok in (({4, 5}, False), ({5, 6}, False), ({4, 6}, True)):
        try:
            c.check_allowed(x, c.SLOT, sounding)
            assert ok
        except c.NotAllowed:
            assert not ok


# ---- firmware 1.3.68 (OpenRig v1.5.11)

def test_68_writes_need_exact_lengths_and_a_silent_slot():
    for cmd, n in ((0x57, 34), (0x59, 10), (0x5B, 5)):   # 0x57: 33, or 34 with a block (1.3.73)
        assert permitted(m(cmd, 9, *[0] * (n - 1)))
        assert not permitted(m(cmd, 9, *[0] * n)) and not permitted(m(cmd, 9, *[0] * (n - 2 - (cmd == 0x57))))
        assert not permitted(m(cmd, 0x7F, *[0] * (n - 1)))        # the live preset
        with pytest.raises(c.NotAllowed):
            c.check_allowed(m(cmd, 9, *[0] * (n - 1)), c.SLOT, {9})


def test_68_layout_reads_and_writes_the_extra_records():
    st = c.SlotState({n: bytes(k) for n, k in c._LAYOUT})
    st = st.replace(num_blocks=bytes([14]))
    assert not st.has_extras and len(st.write_messages(3)) == 9
    x = st.with_extras().replace(nam_cal=bytes([5, 1, 30, 1, 112, 1, 112, 1, 112]),
                                 eq_cuts=bytes([2, 30, 100, 5, 0x7F, 0, 127, 0, 10, 0, 90, 0]),
                                 dly_duck=b"\x28", frz_motion=b"\x5a")
    body = b"".join(x[n] for n, _ in c._LAYOUT_68)
    assert len(body) == c.STATE_LEN_68 == 330
    back = c.SlotState.parse(bytes(c.HEADER) + b"\x63" + body + b"\xF7")
    assert back.has_extras and back.differences(x) == [] and back["scalars"] == x["scalars"]
    msgs = x.write_messages(3)
    for mm, _ in msgs:
        c.check_allowed(mm, c.SLOT, {0})
    assert msgs[3][0] == c.msg(0x3F, bytes([3]) + x["fx_tone"] + b"\x28\x5a")
    sets = [mm for mm, _ in msgs if mm[4] == 0x5B and mm[7:10] != bytes([0, 127, 0])]
    assert sets == [c.msg(0x5B, bytes([3, 2, 30, 100, 5])), c.msg(0x5B, bytes([3, 10, 0, 90, 0]))]
    assert back.without_extras().differences(st) == [] and not back.without_extras().has_extras


# ---- firmware 1.3.73 (OpenRig v1.5.15)

def test_73_layout_reads_and_writes_the_interval_and_each_dynamic_eq():
    st = c.SlotState({n: bytes(k) for n, k in c._LAYOUT}).replace(num_blocks=bytes([14]))
    st = st.with_block(6, bytes([1, 15 << 3, 0, 0, 0, 0])).with_block(11, bytes([0, 15 << 3, 0, 0, 0, 0]))
    x = st.with_73()
    assert x["rev_ext"] == b"\0" and x["dyneq_blocks"] == b"\x02" + b"\x06" + x["dyneq"] + b"\x0b" + x["dyneq"]
    own = bytes([2]) + bytes([6]) + bytes(range(32)) + bytes([11]) + bytes(range(40, 72))
    x = x.replace(rev_ext=b"\x03", dyneq_blocks=own, dly_duck=b"\x05")
    body = b"".join(x[n] for n, _ in c.layout(x))
    assert len(body) == c.STATE_LEN_73 + 66 == 398
    back = c.SlotState.parse(bytes(c.HEADER) + b"\x63" + body + b"\xF7")
    assert back.has_73 and back.differences(x) == [] and back["scalars"] == x["scalars"]
    msgs = x.write_messages(3)
    for mm, _ in msgs:
        c.check_allowed(mm, c.SLOT, {0})
    assert msgs[3][0] == c.msg(0x3F, bytes([3]) + x["fx_tone"] + b"\x05\x00\x03")
    assert [mm for mm, _ in msgs if mm[4] == 0x57] == [
        c.msg(0x57, bytes([3]) + x["dyneq"]),                       # every block, dropping their own
        c.msg(0x57, bytes([3]) + bytes(range(32)) + b"\x06"), c.msg(0x57, bytes([3]) + bytes(range(40, 72)) + b"\x0b")]
    assert not back.without_73().has_73 and back.without_73().has_extras and not back.without_extras().has_73
    assert back.with_73() is back and x.replace(rev_ext=b"\x01").differences(back) == ["rev_ext"]
    for n in (0, 10):                                               # 332 to 662 bytes
        y = st.with_73().replace(dyneq_blocks=bytes([n]) + bytes(33 * n))
        assert c.SlotState.parse(bytes(c.HEADER) + b"\x63" + b"".join(y[k] for k, _ in c.layout(y)) + b"\xF7").has_73
    with pytest.raises(c.ProtocolError, match="doesn't know"):      # the count doesn't match the length
        c.SlotState.parse(bytes(c.HEADER) + b"\x63" + body[:324] + b"\x01" + body[325:] + b"\xF7")
    assert not permitted(m(0x57, 9, *[0] * 32, 14))                 # not a block


# ---- firmware 1.3.75 and 1.3.81 (OpenRig v1.5.16 and v1.5.20-rc.1)

def test_longer_ping_replies():
    for fw, n in ((73, 24), (75, 43), (81, 44)):
        p = bytearray(c.HEADER) + bytes([0x41, 1, 3, 16, 4, 81, 0x1F, 0, 2])
        p += bytes(n - len(p))
        p[21], p[22], p[-1] = fw, 1, 0xF7
        g = c.parse_ping(bytes(p))
        assert g.fw == (1, 3, fw) and g.active == 4 and g.filled == [0, 1, 2, 3, 4, 15] and g.from_flash
    with pytest.raises(c.ProtocolError):
        c.parse_ping(bytes(p[:22]) + b"\xF7")


def test_141_ping_and_effects():
    p = bytearray(c.HEADER) + bytes([0x41, 1, 4, 16, 4, 81, 0x1F, 0, 2]) + bytes(32)
    p[8], p[21], p[43], p[44] = 20, 1, 1, 0xF7
    g = c.parse_ping(bytes(p))
    assert len(p) == 45 and g.fw == (1, 4, 1) and g.active == 148 and g.filled == [0, 1, 2, 3, 4, 15]
    st = c.SlotState({n: bytes(k) for n, k in c._LAYOUT}).replace(num_blocks=bytes([14]))
    for model in range(7):                                          # only the first of Extended FX has bands
        assert st.with_block(6, bytes([1, 15 << 3 | model, 0, 0, 0, 0])).dyneq_blocks() == [6] * (model == 0)


def test_81_layout_reads_and_writes_each_band_eq():
    st = c.SlotState({n: bytes(k) for n, k in c._LAYOUT}).replace(num_blocks=bytes([14]), eq_ext=bytes(range(32)),
                                                                  eq_cut=bytes([20, 100]))
    st = st.with_block(6, bytes([1, 15 << 3, 0, 0, 0, 0])).with_block(5, bytes([1, 4, 0, 0, 0, 0]))
    st = st.with_block(10, bytes([0, 4 << 3 | 6, 0, 0, 0, 0])).with_block(2, bytes([1, 4 << 3 | 3, 0, 0, 0, 0]))
    assert st.eq_blocks() == [5, 10]                                # block 2's EQ has no bands
    x = st.with_81()
    assert x["eq_blocks"] == b"\x02\x05" + st["eq_ext"] + b"\x0a" + st["eq_ext"]
    x = x.replace(eq_blocks=b"\x02\x05" + bytes(range(32)) + b"\x0a" + bytes(range(40, 72)))
    body = b"".join(x[n] for n, _ in c.layout(x))
    assert len(body) == c.STATE_LEN_81 + 99 == 432
    back = c.SlotState.parse(bytes(c.HEADER) + b"\x63" + body + b"\xF7")
    assert back.has_81 and back.differences(x) == [] and back["scalars"] == x["scalars"] and back.with_81() is back
    msgs = x.write_messages(3)
    for mm, _ in msgs:
        c.check_allowed(mm, c.SLOT, {0})
    assert [mm for mm, _ in msgs if mm[4] == 0x3B] == [
        c.msg(0x3B, bytes([3]) + bytes(range(32)) + b"\x14\x64"),        # every block, dropping their own
        c.msg(0x3B, bytes([3]) + bytes(range(32)) + b"\x14\x64\x05"),
        c.msg(0x3B, bytes([3]) + bytes(range(40, 72)) + b"\x14\x64\x0a")]
    assert back.without_81().has_73 and not back.without_81().has_81
    assert not back.without_73().has_81 and not back.without_extras().has_81
    reply = lambda s: bytes(c.HEADER) + b"\x63" + b"".join(s[k] for k, _ in c.layout(s)) + b"\xF7"
    for a in range(11):                                             # no length is taken for the wrong layout
        y = st.with_73().replace(dyneq_blocks=bytes([a]) + bytes(33 * a))
        assert not c.SlotState.parse(reply(y)).has_81
        for b in range(11 - a):
            got = c.SlotState.parse(reply(y.with_81().replace(eq_blocks=bytes([b]) + bytes(33 * b))))
            assert got.has_81 and got["dyneq_blocks"][0] == a and got["eq_blocks"][0] == b
    with pytest.raises(c.ProtocolError, match="doesn't know"):      # the count doesn't match the length
        c.SlotState.parse(bytes(c.HEADER) + b"\x63" + body[:358] + b"\x01" + body[359:] + b"\xF7")
    for blk in range(128):
        assert permitted(m(0x3B, 9, *[0] * 34, blk)) == (blk in c.EQ_BLOCKS)
    assert not permitted(m(0x3B, 9, *[0] * 34, 5, 0)) and not permitted(m(0x3B, 0, *[0] * 34, 5))
