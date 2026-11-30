import sys, re, collections
f = sys.argv[1]
names = {}
ev = []
for l in open(f, errors='replace'):
    if '[tl] ' not in l:
        continue
    p = l.split('[tl] ', 1)[1].split()
    if p[0] == 'thread':
        names[int(p[1])] = ' '.join(p[2:])
        continue
    if len(p) == 6 and p[0].lstrip('-').isdigit():
        ev.append(tuple(map(int, p)))
src = open('src/common/perfWaits.h').read()
blk = src.split('enum class Wait')[1].split('};')[0]
wn = [m.group(1) for m in re.finditer(r'^\s*([A-Z]\w+),', blk, re.M)]
ev.sort()
t0 = ev[0][0]
t1 = ev[-1][0]
span = (t1 - t0) / 1e6
print('events', len(ev), 'span_s', round(span, 2))
print(collections.Counter(e[1] for e in ev))
qsub = {}
done = {}
dtid = {}
for ts, k, tid, a, b, d in ev:
    if k == 2:
        qsub[b] = ts - d
    if k == 3:
        done[b] = ts
        dtid[b] = tid
cc = collections.Counter(dtid.values())
print('done tids', {names.get(k,k):v for k,v in cc.items()})
LO=int(sys.argv[2]) if len(sys.argv)>2 else 20000
ticks = sorted(t for t in done if t in qsub and t>=LO)
lat=[done[t]-qsub[t] for t in ticks]
lat.sort(); print('submit->done latency us p10/50/90', lat[len(lat)//10], lat[len(lat)//2], lat[9*len(lat)//10])
idle = 0
prev = None
gaps = []
for t in ticks:
    if prev is not None:
        g = qsub[t] - prev
        if g > 0:
            idle += g
            gaps.append((g, t))
    prev = done[t]
tot = done[ticks[-1]] - done[ticks[0]]
print('ticks', len(ticks), 'gpu span ms', tot / 1e3, 'idle ms', idle / 1e3, 'pct', round(100 * idle / tot, 1))
gaps.sort(reverse=True)
print('top gaps us', [g for g, _ in gaps[:10]], 'n>1ms', sum(1 for g, _ in gaps if g > 1000))
tw = collections.defaultdict(collections.Counter)
cnt = collections.defaultdict(collections.Counter)
nm = lambda a: wn[a] if a < len(wn) else a
for ts, k, tid, a, b, d in ev:
    if k == 0:
        th = names.get(tid, tid)
        tw[th][nm(a)] += d
        cnt[th][nm(a)] += 1
for th, c in tw.items():
    print(th, {k: (round(v / span / 1e3, 1), cnt[th][k]) for k, v in c.most_common(7)}, '(ms/s, count)')
ov = collections.Counter()
tot_g = 0
waits = sorted((ts - d, ts, names.get(tid, tid), nm(a)) for ts, k, tid, a, b, d in ev if k == 0 and d > 200)
for g, t in gaps:
    if g < 500:
        continue
    ge = qsub[t]
    gs = ge - g
    tot_g += g
    for s, e, th, w in waits:
        if s > ge:
            break
        o = min(e, ge) - max(s, gs)
        if o > 0:
            ov[(th, w)] += o
print('overlap of waits with gaps>0.5ms (ms); gap total ms', tot_g / 1e3)
for k, v in ov.most_common(12):
    print(' ', k, round(v / 1e3, 1))
