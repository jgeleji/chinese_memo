#!/usr/bin/env python3
# ---------------------------------------------------------------------------
# wblockdriver.py - scripted headless test driver for write_sdl BLOCK MODE
#
# Exercises the block-of-6 flow end to end (the free-practice flow is the
# domain of wdriver.py, which pins CM_WRITE_FREE=1):
#   - empty wstatus: block 1 must be the 6 simplest fresh characters (mirror
#     of build_block(): ~30% new, fewest-strokes first, worst-record first)
#   - a whole clean pass: exact strokes through the Mapper mirror, one recap
#     per block, wstatus written ONLY at block end (one row per char)
#   - a mistake: reversed stroke at some position -> QUIZ demotes to LEARN
#     (mode=learn, strokes restart), the char is then learned, and the whole
#     pass restarts at question 1 (pos=1/6 restarts=1); second pass exact
#   - block verdicts: failed char ends with ok=1 fail=1 (weak: no ok credit),
#     the other 14 with ok=2, the fresh ones with ok=1
#   - CM_WBLOCK_MAX=2: the app exits right after block 2's recap is painted
#   - second run: an INTERRUPTED block (@QUIT mid-pass) must not change
#     wstatus.txt at all
#
# Usage: python3 tools/wblockdriver.py [--build DIR] [--run DIR] [--seed N]
# Exits 0 when every check passed.
# ---------------------------------------------------------------------------

import argparse
import math
import os
import shutil
import subprocess
import sys
import time

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

ap = argparse.ArgumentParser()
ap.add_argument("--build", default="/tmp/opencode/cm_build")
ap.add_argument("--run", default="/tmp/opencode/wblockrun")
ap.add_argument("--seed", default="42")
ap.add_argument("--win", default="720x1440")
ap.add_argument("--dump", action="store_true")
args = ap.parse_args()

W, H = (int(v) for v in args.win.split("x"))
RUN = args.run

fails = []
checks = 0


def check(cond, what):
    global checks
    checks += 1
    print("  %s %s" % ("ok  " if cond else "FAIL", what))
    if not cond:
        fails.append(what)


# ---------------------------------------------------------------------------
# run dir + launch (empty wstatus: the whole scenario starts from no record)
# ---------------------------------------------------------------------------
if os.path.isdir(RUN):
    shutil.rmtree(RUN)
os.makedirs(RUN)
for f in ("write_data.txt", "write_pinyin.txt", "union_q.txt"):
    shutil.copy(os.path.join(REPO, f), RUN)
os.makedirs(os.path.join(RUN, "assets"))
shutil.copy(os.path.join(REPO, "assets", "NotoSansSC.ttf"),
            os.path.join(RUN, "assets"))
KEYS = os.path.join(RUN, "keys.txt")
STATE = os.path.join(RUN, "state.txt")
open(KEYS, "w").close()

subprocess.call(["pkill", "-x", "write_sdl"])
time.sleep(0.2)

base_env = dict(os.environ)
base_env.update({
    "SDL_VIDEODRIVER": "dummy",
    "CM_WINDOW": args.win,
    "CM_SEED": args.seed,
})
if args.dump:
    os.makedirs(os.path.join(RUN, "frames"))
    base_env["CM_DUMP_DIR"] = os.path.join(RUN, "frames")

env = dict(base_env)
env["CM_KEYS_FILE"] = KEYS
env["CM_STATE_FILE"] = STATE
env["CM_WBLOCK_MAX"] = "2"

applog = open(os.path.join(RUN, "app.log"), "w")
proc = subprocess.Popen([os.path.join(args.build, "write_sdl")], cwd=RUN, env=env,
                        stdout=applog, stderr=applog)

procs = [proc]


def reap():
    for p in procs:
        if p.poll() is None:
            p.terminate()
            try:
                p.wait(timeout=2)
            except subprocess.TimeoutExpired:
                p.kill()
    applog.close()


import atexit
atexit.register(reap)

# ---------------------------------------------------------------------------
# app data + the same selection math build_block() uses (write_sdl.cpp)
# NB: WBLOCK_SIZE in the app (chars per block); change both together
# ---------------------------------------------------------------------------
WB = 6

chars = {}
with open(os.path.join(RUN, "write_data.txt"), encoding="utf-8") as fh:
    for line in fh:
        s = line.rstrip("\n")
        if s.startswith("#G ") or not s:
            continue
        f = s.split("\t")
        if len(f) < 4:
            continue
        strokes = []
        for poly in f[3:]:
            v = [float(t) for t in poly.split()]
            strokes.append([(v[i], v[i + 1]) for i in range(0, len(v), 2)])
        chars[f[0]] = {"strokes": strokes}

words = []
with open(os.path.join(RUN, "union_q.txt"), encoding="utf-8") as fh:
    for line in fh:
        s = line.rstrip("\n")
        if not s or "|" not in s:
            continue
        cn = s.split("|", 1)[0]
        hanzi = [c for c in cn if c in chars]
        if hanzi:
            words.append(hanzi)


def polylen(pts):
    return sum(math.dist(pts[i], pts[i + 1]) for i in range(len(pts) - 1))


def worst_char(hanzi, ok, fail):
    """mirror of worst_char_of(): first char wins score ties"""
    best, bs = hanzi[0], -10**9
    for c in hanzi:
        sc = fail.get(c, 0) * 3 - ok.get(c, 0)
        if sc > bs:
            bs, best = sc, c
    return best


def build_block(ok, fail):
    """mirror of build_block(): returns (chars, nnew) for the next block"""
    fresh, stale = [], []
    for hz in words:
        c = worst_char(hz, ok, fail)
        score = fail.get(c, 0) * 3 - ok.get(c, 0)
        row = (c, len(chars[c]["strokes"]), score)
        (fresh if not ok.get(c) and not fail.get(c) else stale).append(row)
    fresh.sort(key=lambda t: t[1])          # stable, fewest strokes first
    stale.sort(key=lambda t: -t[2])         # stable, worst record first
    inch, fi, si, slots, nnew, blk = set(), 0, 0, 0, 0, []
    while len(blk) < WB:
        slots += 1
        take_new = fi < len(fresh) and (not stale or 10 * (nnew + 1) <= 3 * slots)
        pushed = False
        for rnd in (0, 1):
            if pushed:
                break
            want_new = take_new if rnd == 0 else not take_new
            lst, idx = (fresh, fi) if want_new else (stale, si)
            while idx < len(lst) and lst[idx][0] in inch:
                idx += 1
            if idx < len(lst):
                inch.add(lst[idx][0])
                blk.append(lst[idx][0])
                if want_new:
                    nnew += 1
                    fi = idx + 1
                else:
                    si = idx + 1
                pushed = True
        if not pushed:
            break
    return blk, nnew


# replicates make_mapper() + Mapper::map from write_sdl.cpp (C truncates ints)
def mapped_pts(ch, scope, box):
    x, y, s = box
    pts = [p for si in scope for p in chars[ch]["strokes"][si]]
    x0, y0 = min(p[0] for p in pts), min(p[1] for p in pts)
    x1, y1 = max(p[0] for p in pts), max(p[1] for p in pts)
    sc = 0.88 * s / max(max(1.0, x1 - x0), max(1.0, y1 - y0))
    cxm, cym = (x0 + x1) / 2.0, (y0 + y1) / 2.0
    return [(int(x + s / 2.0 + (p[0] - cxm) * sc),
             int(y + s / 2.0 - (p[1] - cym) * sc))
            for si in scope for p in chars[ch]["strokes"][si]], sc


def densify(pts):
    out = [pts[0]]
    for a, b in zip(pts, pts[1:]):
        n = max(1, int(math.dist(a, b) / 7))
        for k in range(1, n + 1):
            f = k / n
            out.append((a[0] + f * (b[0] - a[0]), a[1] + f * (b[1] - a[1])))
    return out


# ---------------------------------------------------------------------------
# protocol (same driver contract as wdriver.py)
# ---------------------------------------------------------------------------
def send(line):
    with open(KEYS, "a") as fh:
        fh.write(line + "\n")


def state():
    try:
        with open(STATE, encoding="utf-8") as fh:
            return fh.read().strip()
    except OSError:
        return ""


def parse_state(s):
    d = {}
    for tok in s.split():
        if "=" in tok:
            k, v = tok.split("=", 1)
            d[k] = v
    return d


def cur():
    return parse_state(state())


def wait_state(sub, why, timeout=15.0):
    send("@WAIT " + sub)
    t0 = time.time()
    while time.time() - t0 < timeout:
        # one read, then decide: the app rewrites this file every frame, so
        # two separate reads could disagree (state first, process second:
        # CM_WBLOCK_MAX exits right after the recap line is written, and
        # that line is exactly what we wait for)
        s = state()
        if sub in s:
            return parse_state(s)
        if proc.poll() is not None:
            raise SystemExit("app exited early (rc=%s) waiting for %r (%s)"
                             % (proc.returncode, sub, why))
        time.sleep(0.01)
    raise SystemExit("TIMEOUT waiting for %r (%s); last state: %s"
                     % (sub, why, state()))


def read_box(st):
    return tuple(int(v) for v in st["box"].split(","))


def stroke_request(ch, st, kind="exact"):
    """block mode draws the WHOLE char: scope is every stroke"""
    scope = list(range(len(chars[ch]["strokes"])))
    idx = int(st["stroke"].split("/")[0]) - 1
    rp, sc = mapped_pts(ch, scope, read_box(st))
    base = sum(len(chars[ch]["strokes"][si]) for si in scope[:idx])
    n = len(chars[ch]["strokes"][scope[idx]])
    seg = rp[base:base + n]
    if kind == "reversed":
        seg = seg[::-1]
    return densify(seg), sc


def do_stroke(pts):
    send("@STROKE " + " ".join("%d,%d" % (int(px), int(py)) for px, py in pts))


def next_expect(st):
    i, n = (int(v) for v in st["stroke"].split("/"))
    if i < n:
        return "stroke=%d/" % (i + 1)
    return "phase=done"


def draw_char_done(ch, kind="exact"):
    """draw every remaining stroke of the current character"""
    for _ in range(40):
        st = wait_state("phase=draw", "draw %s" % ch)
        before = st
        pts, _ = stroke_request(ch, st, kind)
        do_stroke(pts)
        st = wait_state(next_expect(before), "accept stroke %s of %s"
                        % (before["stroke"], ch))
        if st["phase"] == "done":
            return st
    raise SystemExit("draw_char_done ran away on %s" % ch)


# ---------------------------------------------------------------------------
# block 1: clean pass over the 15 simplest fresh characters
# ---------------------------------------------------------------------------
print("== boot into block mode")
st = wait_state("WAIT seq=", "first state line")
check(st.get("phase") == "draw", "block mode starts in draw (no pick/split)")
check(st.get("split") == "off", "splits are off in block mode")
check(st.get("mode") == "quiz", "a fresh question starts in QUIZ")
check(st.get("block") == "1" and st.get("pos") == "1/%d" % WB
      and st.get("restarts") == "0", "state carries block fields (%s)"
      % st.get("block"))

exp_b1, new_b1 = build_block({}, {})
check(len(exp_b1) == WB and new_b1 == WB,
      "block1 is %d fresh chars (new=%d)" % (WB, new_b1))

print("== block 1 clean pass (exact strokes)")
got_b1 = []
for pos in range(WB):
    st = wait_state("phase=draw", "block1 question %d" % (pos + 1))
    check(st.get("char") == exp_b1[pos] and st.get("pos") == "%d/%d" % (pos + 1, WB),
          "block1 q%d = %s" % (pos + 1, exp_b1[pos]))
    got_b1.append(st["char"])
    st = draw_char_done(st["char"])
check(got_b1 == exp_b1, "block1 frozen order drawn completely")

st = wait_state("phase=recap", "block1 recap")
check(st.get("pos") == "%d/%d" % (WB, WB) and st.get("restarts") == "0",
      "recap after one clean pass, zero restarts")

# wstatus: written at block end, exactly WB rows, one ok per char
rows = [l.rstrip("\n").split("|") for l in open(os.path.join(RUN, "wstatus.txt"),
                                                encoding="utf-8")
        if not l.startswith("#") and l.strip()]
check(len(rows) == WB, "block1 wrote exactly %d wstatus rows" % WB)
check(all(r[0] in exp_b1 and r[2] == "1" and r[3] == "0" for r in rows),
      "block1 rows carry the block tallies (ok=1 fail=0)")

# ---------------------------------------------------------------------------
# block 2: one quiz mistake -> LEARN the char -> whole pass restarts
# ---------------------------------------------------------------------------
print("== tap recap -> block 2")
ok_now = {c: 1 for c in exp_b1}
fail_now = {}
exp_b2, new_b2 = build_block(ok_now, fail_now)
st = cur()
send("@TAP %d,%d" % (W // 2, H - 40))   # any tap starts the next block
# NB: while the recap of block N shows, the state already says block=N+1
# (g_block_no counts COMPLETED blocks), so wait for the q1 position too
st = wait_state("block=2 pos=1/%d" % WB, "block 2 started")
check(st.get("phase") == "draw",
      "block 2 starts at q1 (phase=%s pos=%s)" % (st.get("phase"), st.get("pos")))
check(st.get("char") == exp_b2[0], "block2 q1 = %s" % exp_b2[0])

# the mistake goes at the first position whose first stroke is long enough
# that a reversed drag fails for direction (not just length)
box = read_box(st)
failpos = next(i for i, c in enumerate(exp_b2)
               if polylen(chars[c]["strokes"][0]) * 0.88 * box[2] /
               max(max(1.0, max(p[0] for p in sum(chars[c]["strokes"], [])) -
                       min(p[0] for p in sum(chars[c]["strokes"], []))),
                   max(1.0, max(p[1] for p in sum(chars[c]["strokes"], [])) -
                       min(p[1] for p in sum(chars[c]["strokes"], [])))) >= 0.25 * box[2])
failchar = exp_b2[failpos]
print("  (mistake injected at q%d on %s)" % (failpos + 1, failchar))

# pass 1 of block 2 runs clean up to failpos, where the reversed stroke
# demotes that character; it is then learned and the WHOLE pass restarts
def pass_expect(i, st):
    check(st.get("char") == exp_b2[i] and st.get("pos") == "%d/%d" % (i + 1, WB),
          "block2 q%d = %s" % (i + 1, exp_b2[i]))


got1 = []
for pos in range(failpos + 1):
    st = wait_state("phase=draw", "block2 pass1 q%d" % (pos + 1))
    pass_expect(pos, st)
    got1.append(st["char"])
    if pos < failpos:
        draw_char_done(st["char"])
    else:
        pts, _ = stroke_request(st["char"], st, "reversed")
        do_stroke(pts)
        st = wait_state("mode=learn", "quiz miss demotes to LEARN")
        check(st.get("char") == failchar and st.get("stroke", "").startswith("1/"),
              "demoted char restarts from stroke 1 with the skeleton")
        draw_char_done(st["char"])   # learn mode, exact strokes
st = wait_state("restarts=1", "learned: the whole pass restarts")
check(st.get("pos") == "1/%d" % WB and st.get("block") == "2",
      "restart at question 1 after learning")
check(got1 == exp_b2[:failpos + 1], "pass 1 followed the frozen order")

# pass 2: all six again, this time clean
got_b2 = []
for pos in range(WB):
    st = wait_state("phase=draw", "block2 pass2 q%d" % (pos + 1))
    pass_expect(pos, st)
    got_b2.append(st["char"])
    draw_char_done(st["char"])
check(got_b2 == exp_b2, "block2 frozen order held across the restart")

st = wait_state("phase=recap", "block2 recap")

# ---------------------------------------------------------------------------
# block-2 verdicts in wstatus + app stderr hooks
# ---------------------------------------------------------------------------
rows = {}
for l in open(os.path.join(RUN, "wstatus.txt"), encoding="utf-8"):
    if l.startswith("#") or not l.strip():
        continue
    p = l.rstrip("\n").split("|")
    rows[p[0]] = (int(p[2]), int(p[3]))
check(len(rows) == WB + new_b2,
      "wstatus holds %d + %d fresh rows = %d" % (WB, new_b2, len(rows)))
check(rows.get(failchar) == (1, 1),
      "the failed char is weak: ok=1 fail=1 (%s)" % (rows.get(failchar),))
again2 = set(exp_b1) & set(exp_b2) - {failchar}
check(len(again2) >= 1 and all(rows.get(c) == (2, 0) for c in again2),
      "re-drawn block1 chars earned a second ok (%d shared)" % len(again2))
kept = set(exp_b1) - set(exp_b2)
check(all(rows.get(c) == (1, 0) for c in kept),
      "block1 chars absent from block2 keep their single ok")
fresh2 = [c for c in exp_b2 if c not in exp_b1]
check(len(fresh2) == new_b2 and all(rows.get(c) == (1, 0) for c in fresh2),
      "block2 fresh chars got their first ok")

# ---------------------------------------------------------------------------
# CM_WBLOCK_MAX=2: quit right after the recap frame
# ---------------------------------------------------------------------------
t0 = time.time()
while proc.poll() is None and time.time() - t0 < 5:
    time.sleep(0.05)
check(proc.returncode == 0, "CM_WBLOCK_MAX exits cleanly after the recap")
applog.flush()
log = open(os.path.join(RUN, "app.log"), encoding="utf-8").read()
check("wblock no=1 chars=%d new=%d" % (WB, WB) in log,
      "stderr hook: block1 = %d fresh" % WB)
check("wbdone no=1 pass=1 weak=0" in log, "stderr hook: clean block1")
check("wbdone no=2 pass=2 weak=1" in log, "stderr hook: block2 restarted once")
check(sum(1 for l in log.splitlines() if l.startswith("WRECAP|")) == 2 * WB,
      "two recaps printed 2x%d verdict lines" % WB)
check(any(l.startswith("WRECAP|%s|" % failchar) and "|again|" in l
          for l in log.splitlines()), "the failed char reads 'again' in the recap")

# ---------------------------------------------------------------------------
# run 2: an interrupted block must leave wstatus.txt byte-identical
# ---------------------------------------------------------------------------
print("== interrupted block leaves no trace")
snapshot = open(os.path.join(RUN, "wstatus.txt"), "rb").read()
KEYS2 = os.path.join(RUN, "keys2.txt")
STATE2 = os.path.join(RUN, "state2.txt")
open(KEYS2, "w").close()
env2 = dict(base_env)
env2.update({"CM_KEYS_FILE": KEYS2, "CM_STATE_FILE": STATE2})


def send2(line):
    with open(KEYS2, "a") as fh:
        fh.write(line + "\n")


def state2():
    try:
        with open(STATE2, encoding="utf-8") as fh:
            return fh.read().strip()
    except OSError:
        return ""


applog2 = open(os.path.join(RUN, "app2.log"), "w")
proc2 = subprocess.Popen([os.path.join(args.build, "write_sdl")], cwd=RUN,
                         env=env2, stdout=applog2, stderr=applog2)
procs.append(proc2)

t0 = time.time()
while not os.path.exists(STATE2) and time.time() - t0 < 10 and proc2.poll() is None:
    time.sleep(0.05)
st = ""
for _ in range(300):
    st = state2()
    if "phase=draw" in st:
        break
    time.sleep(0.02)
check("phase=draw" in st and "block=1 " in st,
      "run2 reopens in block mode from the saved records")
send2("@QUIT")
t0 = time.time()
while proc2.poll() is None and time.time() - t0 < 5:
    time.sleep(0.05)
check(proc2.returncode == 0, "quit mid-block exits cleanly")
after = open(os.path.join(RUN, "wstatus.txt"), "rb").read()
check(after == snapshot, "interrupted block changed wstatus.txt not at all")

print("\n%d checks, %d failures" % (checks, len(fails)))
for f in fails:
    print("  - %s" % f)
sys.exit(1 if fails else 0)
