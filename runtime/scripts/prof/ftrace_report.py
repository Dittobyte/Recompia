"""Report on a frame trace written with [prof] trace = <file> (include/nxrt/ftrace.h).

  python ftrace_report.py trace.txt [--skip 8] [--seconds 60] [--stall-ms 50] [--top 8] [--chrome out.json] [--json out.json]
  python ftrace_report.py trace.txt --threads [--skip 12] [--seconds 30]    # per-thread busy/wait, critical path, Wine-cost suspects

Frames are the "frame" marks (one per present, after the limiter wait). The window starts --skip seconds after the first frame and
lasts --seconds. Prints the interval percentiles, the stall count, the time each zone takes per thread, and for the worst stalls
the zones (>= 3 ms) that overlap them on any thread.
"""
import argparse, collections, json, sys


def svc_names():
    import os, re
    f = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'src', 'kernel', 'svc_names.inc')
    d = {}
    try:
        for m in re.finditer(r'NXRT_SVC\((0x[0-9a-fA-F]+),\s*"([^"]+)"', open(f).read()): d[int(m.group(1), 16)] = m.group(2)
    except OSError:
        pass
    return d


SVC = svc_names()


def zname(zones, z, a):
    n = zones.get(z, '?%d' % z)
    return 'svc:' + SVC.get(a, '%d' % a) if n == 'svc' else n


def load(path):
    zones, threads, ev = {}, {}, []
    with open(path, 'r', errors='replace') as f:
        for line in f:
            if line.startswith('# zone '):
                p = line.split(None, 3); zones[int(p[2])] = p[3].strip()
            elif line.startswith('# thread '):
                p = line.split(None, 4); threads[int(p[2])] = (int(p[3]), p[4].strip() if len(p) > 4 else '-')
            elif line and line[0] != '#':
                p = line.split()
                if len(p) == 5:
                    ev.append((int(p[0]), int(p[1]), int(p[2]), int(p[3]), int(p[4])))
    return zones, threads, ev


def pct(v, q):
    if not v: return 0.0
    v = sorted(v); i = min(len(v) - 1, int(q * len(v)))
    return v[i]


def analyse(path, skip=8.0, seconds=60.0, stall_ms=50.0, top=8):
    zones, threads, ev = load(path)
    name = lambda z: zones.get(z, '?%d' % z)
    zn = lambda z, a: zname(zones, z, a)
    frames = sorted(e[0] for e in ev if name(e[3]) == 'frame')
    out = {'frames': 0}
    if len(frames) < 3:
        return out, zones, threads, ev
    t0 = frames[0] + int(skip * 1e9)
    t1 = t0 + int(seconds * 1e9)
    fr = [t for t in frames if t0 <= t <= t1]
    if len(fr) < 3:
        fr = frames; t0, t1 = frames[0], frames[-1]
    iv = [(fr[i] - fr[i - 1]) / 1e6 for i in range(1, len(fr))]
    span = (fr[-1] - fr[0]) / 1e9
    out.update(frames=len(iv), seconds=round(span, 2), fps=round(len(iv) / span, 2) if span else 0,
               p50=round(pct(iv, .5), 3), p90=round(pct(iv, .9), 3), p99=round(pct(iv, .99), 3), p999=round(pct(iv, .999), 3), max=round(max(iv), 2),
               stalls50=sum(1 for d in iv if d > 50), stalls100=sum(1 for d in iv if d > 100), stalls_user=sum(1 for d in iv if d > stall_ms))
    # zone totals per thread inside the window
    tot = collections.defaultdict(lambda: [0, 0, 0, 0])
    for t, d, th, z, a in ev:
        if t < t0 or t > t1 or name(z) == 'frame' or name(z) == 'main.update': continue
        k = (threads.get(th, (0, '?'))[1], zn(z, a))
        r = tot[k]; r[0] += 1; r[1] += d; r[2] = max(r[2], d)
        r[3] += a
    out['zones'] = sorted(([k[0], k[1], v[0], round(v[1] / 1e6, 1), round(v[2] / 1e6, 2)] for k, v in tot.items()), key=lambda r: -r[3])
    # replay phases (nvn_replay.cpp RpPhase): one event per submission, duration = the phase's sum, arg = how many times it ran
    nf = max(1, len(iv))
    out['replay_phases'] = sorted(([k[1], round(v[1] / 1e6 / nf, 3), round(v[3] / nf, 1), round(v[1] / v[3]) if v[3] else 0] for k, v in tot.items() if k[1].startswith('rp.')),
                                  key=lambda r: -r[1])
    # worst stalls
    idx = sorted(range(len(iv)), key=lambda i: -iv[i])[:top]
    st = []
    for i in sorted(idx):
        a, b = fr[i], fr[i + 1]
        ov = collections.defaultdict(float)
        for t, d, th, z, ar in ev:
            if d >= 1e6 and t < b and t + d > a and name(z) not in ('frame', 'main.update'):
                ov[(threads.get(th, (0, '?'))[1], zn(z, ar))] += (min(b, t + d) - max(a, t)) / 1e6
        ovl = sorted(([k[0], k[1], round(v, 1)] for k, v in ov.items()), key=lambda r: -r[2])
        st.append({'at_s': round((a - frames[0]) / 1e9, 2), 'ms': round(iv[i], 1), 'zones': ovl[:14]})
    out['worst'] = st
    return out, zones, threads, ev


def chrome(path, outp):
    zones, threads, ev = load(path)
    te = []
    for th, (tid, nm) in threads.items():
        te.append({'ph': 'M', 'name': 'thread_name', 'pid': 1, 'tid': th, 'args': {'name': '%s (%d)' % (nm, tid)}})
    for t, d, th, z, a in ev:
        n = zones.get(z, '?')
        if d == 0: te.append({'ph': 'i', 'name': n, 'pid': 1, 'tid': th, 'ts': t / 1000, 's': 't'})
        else: te.append({'ph': 'X', 'name': n if n != 'svc' else 'svc %d' % a, 'pid': 1, 'tid': th, 'ts': t / 1000, 'dur': d / 1000, 'args': {'arg': a}})
    json.dump({'traceEvents': te}, open(outp, 'w'))


# ---- per-thread report (--threads) -------------------------------------------------------------------------------------------
# Zones nest on a thread (present > present.tex, hle:* > gpu.wait, ...), so sums are taken as interval unions / self times.
# Not CPU zones, skipped: instants (dur 0), "frame", rp.* (synthetic per-submission phase sums that overlap "replay"), gpu.exec and
# gp:* (GPU timestamps), lat.* marks. svc:* and hle:* are only recorded when they took >= 100 us, so shorter calls are invisible.
WAIT_ZONES = {'gpu.wait', 'sync.wait', 'lowlat.gpu_wait', 'present.backpressure', 'slot.acquire', 'pool.wait', 'tex.prep.wait',
              'pipe.libwait', 'limiter'}
WAIT_SVCS = {'SleepThread', 'SleepSystem', 'WaitSynchronization', 'WaitProcessWideKeyAtomic', 'WaitForAddress', 'ArbitrateLock'}
WINE_SVCS = ['SleepThread', 'WaitSynchronization', 'ArbitrateLock', 'ArbitrateUnlock', 'SignalProcessWideKey', 'WaitProcessWideKeyAtomic']


def is_wait(n):
    return n in WAIT_ZONES or (n.startswith('svc:') and n[4:] in WAIT_SVCS)


def merge(iv):
    iv = sorted(iv); out = []
    for a, b in iv:
        if out and a <= out[-1][1]: out[-1][1] = max(out[-1][1], b)
        else: out.append([a, b])
    return out


class Cover:
    """Merged intervals with prefix sums: overlap(a, b) = covered ns inside [a, b]."""
    def __init__(self, iv):
        import bisect
        self.bs = bisect; self.m = merge(iv); self.s = [m[0] for m in self.m]
        self.pre = [0]
        for a, b in self.m: self.pre.append(self.pre[-1] + b - a)

    def upto(self, x):
        i = self.bs.bisect_right(self.s, x) - 1
        if i < 0: return 0
        a, b = self.m[i]
        return self.pre[i] + min(x, b) - a

    def overlap(self, a, b): return self.upto(b) - self.upto(a)


def corr(x, y):
    n = len(x); mx, my = sum(x) / n, sum(y) / n
    sx = sum((a - mx) ** 2 for a in x) ** .5; sy = sum((b - my) ** 2 for b in y) ** .5
    return sum((a - mx) * (b - my) for a, b in zip(x, y)) / (sx * sy) if sx and sy else 0.0


def threads_report(path, skip=12.0, seconds=30.0, top=5):
    zones, threads, ev = load(path)
    name = lambda z: zones.get(z, '?%d' % z)
    frames = sorted(e[0] for e in ev if name(e[3]) == 'frame')
    if len(frames) < 3: return None
    t0 = frames[0] + int(skip * 1e9); t1 = t0 + int(seconds * 1e9)
    fr = [t for t in frames if t0 <= t <= t1]
    if len(fr) < 3: fr = frames
    t0, t1 = fr[0], fr[-1]
    nf = len(fr) - 1
    ivl = [(fr[i + 1] - fr[i]) / 1e6 for i in range(nf)]
    bythread = collections.defaultdict(list)
    for t, d, th, z, a in ev:
        n = name(z)
        if d <= 0 or t + d < t0 or t > t1 or n in ('frame', 'gpu.exec') or n.startswith(('rp.', 'gp:', 'lat.')): continue
        bythread[th].append((t, d, zname(zones, z, a)))
    res = []
    wine = collections.defaultdict(lambda: [0, 0])   # (svc, group) -> [calls, ns]; group = main / nvn-render / other
    for th, evs in bythread.items():
        evs.sort(key=lambda e: (e[0], -e[1]))
        selft = collections.defaultdict(lambda: [0, 0]); stack = []   # entries: [end, name, child_ns, dur]
        tid, nm = threads.get(th, (0, '?'))
        grp = nm if nm in ('main', 'nvn-render') else 'other'

        def pop():
            e, n, ch, d = stack.pop()
            r = selft[n]; r[0] += 1; r[1] += d - ch
            if stack: stack[-1][2] += d
        for t, d, n in evs:
            while stack and stack[-1][0] <= t: pop()
            stack.append([t + d, n, 0, d])
            if n.startswith('svc:') and n[4:] in WINE_SVCS:
                w = wine[(n[4:], grp)]; w[0] += 1; w[1] += d
        while stack: pop()
        cov = Cover([(t, t + d) for t, d, n in evs])
        wcov = Cover([(t, t + d) for t, d, n in evs if is_wait(n)])
        busy, wait, unt = [], [], []   # per frame, ms
        for i in range(nf):
            a, b = fr[i], fr[i + 1]
            c, w = cov.overlap(a, b), wcov.overlap(a, b)
            busy.append((c - w) / 1e6); wait.append(w / 1e6); unt.append(((b - a) - c) / 1e6)
        tz = sorted(((n, v[0], v[1] / 1e6 / nf) for n, v in selft.items()), key=lambda r: -r[2])[:top]
        gapwork = nm == 'main'    # the game thread's gap is lifted code; on every other thread a gap is mostly idle (waits < 100 us are not traced)
        res.append({'idx': th, 'tid': tid, 'name': nm, 'events': len(evs), 'busy': busy, 'wait': wait, 'untraced': unt, 'top': tz,
                    'work': [b + (u if gapwork else 0.0) for b, u in zip(busy, unt)]})
    res.sort(key=lambda r: -sum(r['work']))
    slow = sorted(range(nf), key=lambda i: -ivl[i])[:max(1, nf // 10)]     # the slowest 10 % of frames
    wins = collections.Counter()
    for i in range(nf):
        if res: wins[max(res, key=lambda r: r['work'][i])['idx']] += 1
    for r in res:
        r['corr'] = corr(r['work'], ivl); r['wins'] = wins[r['idx']]
        r['slow'] = sum(r['work'][i] for i in slow) / max(1, len(slow))
    return {'frames': nf, 'seconds': (t1 - t0) / 1e9, 'ivl': ivl, 'threads': res, 'wine': wine}


def print_threads(r, top=5):
    if not r: print('no frames in the trace'); return 1
    nf, iv = r['frames'], r['ivl']
    print('window %.1fs, %d frames = %.1f fps, frame interval avg %.2f ms (p50 %.2f p99 %.2f)' % (r['seconds'], nf, nf / r['seconds'], sum(iv) / nf, pct(iv, .5), pct(iv, .99)))
    print('\nPer thread, ms per frame. busy = traced zone time minus waits; wait = svc wait/sleep + gpu/sync/limiter/backpressure waits;')
    print('gap = time inside no zone. work = busy, plus gap on the main (game) thread only (its gap is lifted code and waits < 100 us: an upper bound;')
    print('on other threads a gap is mostly idle). corr = correlation of work with the frame interval; slow10 = mean work in the slowest 10 % of frames; crit% = share of')
    print('frames in which the thread has the largest work. Parked threads (work < 0.2 ms/frame) are only counted; top zones are listed for the 6 busiest.')
    print('  %-16s %5s %7s %7s %7s %7s %7s %6s %6s' % ('thread', 'ev/f', 'busy', 'wait', 'gap', 'work', 'slow10', 'corr', 'crit%'))
    shown = [t for t in r['threads'] if sum(t['work']) / nf >= 0.2]
    for t in shown:
        print('  %-16s %5.0f %7.2f %7.2f %7.2f %7.2f %7.2f %6.2f %5.0f%%' % ((t['name'] or '-')[:16], t['events'] / nf, sum(t['busy']) / nf, sum(t['wait']) / nf,
              sum(t['untraced']) / nf, sum(t['work']) / nf, t['slow'], t['corr'], 100.0 * t['wins'] / nf))
    rest = [t for t in r['threads'] if t not in shown]
    print('  (+ %d parked threads, work < 0.2 ms/frame)' % len(rest))
    for t in shown:
        print('\n  %s (tid %d): top zones by self ms/frame (count/frame)' % (t['name'], t['tid']))
        for n, c, ms in t['top']: print('      %-34s %8.3f  (%.1f)%s' % (n, ms, c / nf, '  [wait]' if is_wait(n) else ''))
    print('\nWine-cost suspects per frame (svc calls >= 100 us only, so a lower bound; wait time on parked threads is blocking, not cost):')
    print('  %-26s | %-18s | %-18s | %-18s' % ('svc', 'main', 'nvn-render', 'all other threads'))
    print('  %-26s | %8s %9s | %8s %9s | %8s %9s' % ('', 'calls/f', 'ms/f', 'calls/f', 'ms/f', 'calls/f', 'ms/f'))
    for n in WINE_SVCS:
        row = []
        for g in ('main', 'nvn-render', 'other'):
            c, d = r['wine'].get((n, g), [0, 0]); row += [c / nf, d / 1e6 / nf]
        print('  %-26s | %8.2f %9.3f | %8.2f %9.3f | %8.2f %9.3f' % ((n,) + tuple(row)))
    return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('trace'); ap.add_argument('--skip', type=float, default=8); ap.add_argument('--seconds', type=float, default=60)
    ap.add_argument('--stall-ms', type=float, default=50); ap.add_argument('--top', type=int, default=8)
    ap.add_argument('--chrome'); ap.add_argument('--json'); ap.add_argument('--threads', action='store_true')
    a = ap.parse_args()
    if a.threads:
        return print_threads(threads_report(a.trace, a.skip, a.seconds, 5))
    r, zones, threads, ev = analyse(a.trace, a.skip, a.seconds, a.stall_ms, a.top)
    if a.chrome: chrome(a.trace, a.chrome)
    if a.json: json.dump(r, open(a.json, 'w'), indent=1)
    if not r.get('frames'):
        print('no frames in the trace'); return 1
    print('frames %d over %.1fs = %.1f fps | interval ms p50 %.2f p90 %.2f p99 %.2f p99.9 %.2f max %.1f | stalls >50ms %d, >100ms %d' % (
        r['frames'], r['seconds'], r['fps'], r['p50'], r['p90'], r['p99'], r['p999'], r['max'], r['stalls50'], r['stalls100']))
    print('\nzone time in the window (thread, zone, count, total ms, max ms):')
    for z in r['zones'][:30]: print('  %-14s %-16s %7d %10.1f %9.2f' % tuple(z))
    if r.get('replay_phases'):
        print('\nreplay phases per frame (zone, ms/frame, times/frame, ns each):')
        for z in r['replay_phases']: print('  %-16s %9.3f %9.1f %9d' % tuple(z))
    print('\nworst intervals:')
    for s in r['worst']:
        print('  at %.2fs  %.1f ms' % (s['at_s'], s['ms']))
        for z in s['zones']: print('      %-14s %-22s %7.1f ms' % tuple(z))
    return 0


if __name__ == '__main__':
    sys.exit(main())
