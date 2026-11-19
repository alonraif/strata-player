#!/usr/bin/env python3
"""Inject SCTE-35 cues into an existing single-program MPEG-TS (e.g. one made by ffmpeg).

usage: make_scte35_ts.py input.ts output.ts [--pid 500] [--interval 10] [--duration 30]

* PMT: version+1, registration_descriptor "CUEI" in program_info, new ES stream_type 0x86 on --pid,
  CRC_32 recomputed. Every PMT occurrence is rewritten (CC kept continuous on the PMT PID).
* Every --interval seconds of stream time (from the PCR of the program's PCR_PID) a cue is injected,
  alternating splice_insert OUT (out_of_network=1, break_duration=--duration, auto_return=1) and
  splice_insert IN; both use splice_time = current video PTS + 2 s. Each OUT/IN cycle also carries
  one time_signal with a segmentation_descriptor (0x34 Provider Placement Opportunity Start, ADI UPID).
* Cue packets replace null packets (PID 0x1FFF) when one is available near the due time, otherwise
  extra packets are inserted. CC counters on the SCTE-35 PID are continuous.
* Prints a JSON list of the injected events to stdout.

Python 3 standard library only.
"""
import argparse
import json
import sys

TS = 188
PTS_MASK = (1 << 33) - 1


def crc32_mpeg(data):
    crc = 0xFFFFFFFF
    for b in data:
        crc ^= b << 24
        for _ in range(8):
            crc = ((crc << 1) ^ 0x04C11DB7) & 0xFFFFFFFF if crc & 0x80000000 else (crc << 1) & 0xFFFFFFFF
    return crc


class Bits:
    def __init__(self):
        self.val = 0
        self.n = 0

    def put(self, v, nbits):
        self.val = (self.val << nbits) | (v & ((1 << nbits) - 1))
        self.n += nbits
        return self

    def bytes(self):
        assert self.n % 8 == 0, self.n
        return self.val.to_bytes(self.n // 8, "big")


def splice_time(pts):
    b = Bits()
    if pts is None:
        b.put(0, 1).put(0x7F, 7)
    else:
        b.put(1, 1).put(0x3F, 6).put(pts & PTS_MASK, 33)
    return b.bytes()


def splice_info_section(cmd_type, cmd, descriptors=b""):
    body = Bits()
    body.put(0, 8)        # protocol_version
    body.put(0, 1)        # encrypted_packet
    body.put(0, 6)        # encryption_algorithm
    body.put(0, 33)       # pts_adjustment
    body.put(0xFF, 8)     # cw_index
    body.put(0xFFF, 12)   # tier
    body.put(len(cmd), 12)
    body.put(cmd_type, 8)
    payload = body.bytes() + cmd + len(descriptors).to_bytes(2, "big") + descriptors
    section_length = len(payload) + 4
    hdr = Bits().put(0xFC, 8).put(0, 1).put(0, 1).put(3, 2).put(section_length, 12).bytes()
    sec = hdr + payload
    return sec + crc32_mpeg(sec).to_bytes(4, "big")


def splice_insert(event_id, out, pts, duration_s=None):
    b = Bits()
    b.put(event_id, 32).put(0, 1).put(0x7F, 7)
    b.put(1 if out else 0, 1)            # out_of_network_indicator
    b.put(1, 1)                          # program_splice_flag
    b.put(1 if duration_s else 0, 1)     # duration_flag
    b.put(0, 1)                          # splice_immediate_flag
    b.put(1, 1)                          # event_id_compliance_flag
    b.put(0x7, 3)
    cmd = b.bytes() + splice_time(pts)
    if duration_s:
        cmd += Bits().put(1, 1).put(0x3F, 6).put(int(round(duration_s * 90000)), 33).bytes()
    cmd += Bits().put(event_id & 0xFFFF, 16).put(0, 8).put(0, 8).bytes()  # unique_program_id, avail_num, avails_expected
    return splice_info_section(0x05, cmd)


def time_signal_ppo_start(seg_event_id, pts, duration_s, adi):
    upid = adi.encode("ascii")
    d = Bits()
    d.put(seg_event_id, 32).put(0, 1).put(1, 1).put(0x3F, 6)
    d.put(1, 1)   # program_segmentation_flag
    d.put(1, 1)   # segmentation_duration_flag
    d.put(1, 1)   # delivery_not_restricted_flag
    d.put(0x1F, 5)
    d.put(int(round(duration_s * 90000)), 40)
    body = b"CUEI" + d.bytes() + bytes([0x09, len(upid)]) + upid + bytes([0x34, 1, 1, 0, 0])  # type, num, expected, sub_segment
    desc = bytes([0x02, len(body)]) + body
    return splice_info_section(0x06, splice_time(pts), desc)


def ts_packets_for_section(pid, section, cc_start):
    """Packetize one section (pointer_field 0, 0xFF stuffing). Returns (packets, next_cc)."""
    payload = b"\x00" + section
    pkts = []
    cc = cc_start
    for i in range(0, len(payload), 184):
        chunk = payload[i:i + 184]
        chunk += b"\xFF" * (184 - len(chunk))
        hdr = bytes([0x47, (0x40 if i == 0 else 0) | ((pid >> 8) & 0x1F), pid & 0xFF, 0x10 | cc])
        pkts.append(hdr + chunk)
        cc = (cc + 1) & 0xF
    return pkts, cc


def parse_pcr(p):
    afc = (p[3] >> 4) & 3
    if afc & 2 and p[4] >= 7 and p[5] & 0x10:
        base = (p[6] << 25) | (p[7] << 17) | (p[8] << 9) | (p[9] << 1) | (p[10] >> 7)
        return base * 300 + (((p[10] & 1) << 8) | p[11])
    return None


def payload_of(p):
    afc = (p[3] >> 4) & 3
    if not afc & 1:
        return b""
    off = 4 + (1 + p[4] if afc & 2 else 0)
    return p[off:] if off < TS else b""


def parse_pes_pts(pl):
    if len(pl) >= 14 and pl[0:3] == b"\x00\x00\x01" and (pl[7] & 0x80):
        b = pl[9:14]
        return ((b[0] >> 1) & 7) << 30 | b[1] << 22 | (b[2] >> 1) << 15 | b[3] << 7 | b[4] >> 1
    return None


def first_section(packets, pid):
    """Reassemble the first complete section on pid."""
    buf = None
    for p in packets:
        if (((p[1] & 0x1F) << 8) | p[2]) != pid:
            continue
        pl = payload_of(p)
        if p[1] & 0x40:
            if not pl:
                continue
            buf = bytearray(pl[1 + pl[0]:])
        elif buf is not None:
            buf += pl
        if buf is not None and len(buf) >= 3:
            need = 3 + (((buf[1] & 0x0F) << 8) | buf[2])
            if len(buf) >= need:
                return bytes(buf[:need])
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("input")
    ap.add_argument("output")
    ap.add_argument("--pid", type=lambda s: int(s, 0), default=500)
    ap.add_argument("--interval", type=float, default=10.0, help="seconds between cues (stream time)")
    ap.add_argument("--duration", type=float, default=30.0, help="break_duration of OUT cues, seconds")
    args = ap.parse_args()

    data = open(args.input, "rb").read()
    if len(data) < TS or data[0] != 0x47:
        sys.exit("input does not start with a 188-byte TS packet")
    if len(data) % TS:
        data = data[: len(data) - len(data) % TS]
    packets = [data[i:i + TS] for i in range(0, len(data), TS)]
    if any(p[0] != 0x47 for p in packets[:1000]):
        sys.exit("input is not 188-byte aligned TS")

    pat = first_section(packets, 0)
    if not pat or pat[0] != 0:
        sys.exit("no PAT found")
    progs = [((pat[i] << 8) | pat[i + 1], ((pat[i + 2] & 0x1F) << 8) | pat[i + 3])
             for i in range(8, len(pat) - 4, 4)]
    progs = [p for p in progs if p[0] != 0]
    if len(progs) != 1:
        sys.exit("expected exactly one program, found %d" % len(progs))
    prog_num, pmt_pid = progs[0]
    pmt = first_section(packets, pmt_pid)
    if not pmt or pmt[0] != 2:
        sys.exit("no PMT found on PID 0x%X" % pmt_pid)

    version = (pmt[5] >> 1) & 0x1F
    pcr_pid = ((pmt[8] & 0x1F) << 8) | pmt[9]
    pil = ((pmt[10] & 0x0F) << 8) | pmt[11]
    prog_info = pmt[12:12 + pil]
    es_loop = pmt[12 + pil:len(pmt) - 4]
    video_pid = None
    i = 0
    while i + 5 <= len(es_loop):
        st = es_loop[i]
        epid = ((es_loop[i + 1] & 0x1F) << 8) | es_loop[i + 2]
        esl = ((es_loop[i + 3] & 0x0F) << 8) | es_loop[i + 4]
        if epid == args.pid:
            sys.exit("PID %d is already used in the PMT" % args.pid)
        if video_pid is None and st in (0x01, 0x02, 0x10, 0x1B, 0x24, 0x33):
            video_pid = epid
        i += 5 + esl
    if any((((p[1] & 0x1F) << 8) | p[2]) == args.pid for p in packets):
        sys.exit("PID %d already carries packets" % args.pid)

    new_prog_info = prog_info
    if b"\x05\x04CUEI" not in prog_info:
        new_prog_info = b"\x05\x04CUEI" + prog_info
    new_es = es_loop + bytes([0x86, 0xE0 | (args.pid >> 8), args.pid & 0xFF, 0xF0, 0x00])
    body = (pmt[3:5] + bytes([0xC1 | (((version + 1) & 0x1F) << 1)]) + pmt[6:8] + pmt[8:10] +
            bytes([0xF0 | (len(new_prog_info) >> 8), len(new_prog_info) & 0xFF]) + new_prog_info + new_es)
    sec_len = len(body) + 4
    new_pmt = bytes([0x02, 0xB0 | (sec_len >> 8), sec_len & 0xFF]) + body
    new_pmt += crc32_mpeg(new_pmt).to_bytes(4, "big")

    out = []
    events = []
    pmt_cc = None
    scte_cc = 0
    t0 = None
    last_pcr = None
    unwrapped = 0
    last_pts = None
    next_due = None
    cycle = 0
    event_id = 0x1000
    pending = []          # (due_packet_index, packets, event dict)
    null_pid = 0x1FFF
    any_nulls = any((((q[1] & 0x1F) << 8) | q[2]) == null_pid for q in packets)
    pending_since = 0.0    # stream time at which the head of the queue became due
    max_wait = 0.5         # seconds to wait for a null packet before inserting extra packets

    def stream_time():
        return (unwrapped - t0) / 27e6 if t0 is not None else None

    def schedule():
        nonlocal cycle, event_id, next_due, scte_cc
        st = stream_time()
        base_pts = last_pts if last_pts is not None else (unwrapped // 300) & PTS_MASK
        spts = (base_pts + 2 * 90000) & PTS_MASK
        out_cue = cycle % 2 == 0
        if out_cue:
            event_id += 1
        sec = splice_insert(event_id, out_cue, spts, args.duration if out_cue else None)
        pkts, scte_cc = ts_packets_for_section(args.pid, sec, scte_cc)
        ev = {"type": "splice_insert", "out_of_network": out_cue, "event_id": event_id,
              "stream_time": round(st, 3), "splice_pts": spts, "splice_time_s": round(spts / 90000.0, 3)}
        if out_cue:
            ev["break_duration"] = args.duration
            ev["auto_return"] = True
        pending.append((pkts, ev))
        if out_cue:
            adi = "SIGNAL:LP%08X" % event_id
            sec = time_signal_ppo_start(event_id, spts, args.duration, adi)
            pkts, scte_cc = ts_packets_for_section(args.pid, sec, scte_cc)
            pending.append((pkts, {"type": "time_signal", "segmentation_type_id": 0x34,
                                   "segmentation_type": "Provider Placement Opportunity Start",
                                   "segmentation_event_id": event_id, "upid_type": "ADI", "upid": adi,
                                   "duration": args.duration, "stream_time": round(st, 3),
                                   "splice_pts": spts, "splice_time_s": round(spts / 90000.0, 3)}))
        cycle += 1
        next_due += args.interval

    for idx, p in enumerate(packets):
        pid = ((p[1] & 0x1F) << 8) | p[2]
        if pid == pcr_pid:
            pcr = parse_pcr(p)
            if pcr is not None:
                if last_pcr is None:
                    unwrapped = pcr
                    t0 = pcr
                    next_due = 1.0  # first cue one second into the stream
                else:
                    unwrapped += (pcr - last_pcr) % ((1 << 33) * 300)
                last_pcr = pcr
        if pid == (video_pid if video_pid is not None else -1) and p[1] & 0x40:
            pts = parse_pes_pts(payload_of(p))
            if pts is not None:
                last_pts = pts
        if pid == pmt_pid:
            if pmt_cc is None:
                pmt_cc = p[3] & 0xF
            if p[1] & 0x40:
                pkts, pmt_cc = ts_packets_for_section(pmt_pid, new_pmt, pmt_cc)
                out.extend(pkts)
            continue  # original PMT packets (incl. continuations) are replaced
        if t0 is not None and stream_time() >= next_due:
            if not pending:
                pending_since = stream_time()
            schedule()
        if pending and pid == null_pid:
            pkts, ev = pending[0]
            out.append(pkts.pop(0))
            if not pkts:
                ev["packet_index"] = len(out) - 1
                events.append(ev)
                pending.pop(0)
                pending_since = stream_time()
            continue
        out.append(p)
        # no null packet (nearby): insert right after this packet
        while pending and (not any_nulls or stream_time() - pending_since > max_wait):
            pkts, ev = pending.pop(0)
            out.extend(pkts)
            ev["packet_index"] = len(out) - 1
            events.append(ev)

    for pkts, ev in pending:  # flush anything still queued
        out.extend(pkts)
        ev["packet_index"] = len(out) - 1
        events.append(ev)

    with open(args.output, "wb") as f:
        f.write(b"".join(out))
    json.dump(events, sys.stdout, indent=2)
    sys.stdout.write("\n")


if __name__ == "__main__":
    main()
