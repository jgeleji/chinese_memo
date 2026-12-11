#!/usr/bin/env python3
# End-to-end check of punctuation-insensitive grading (questions.cpp
# datapoint::ask: ASCII punctuation is stripped from BOTH sides of the
# comparison, so an answer differing only in "." "," "?" "!" ... counts as
# right).
#
# Real grading path - no CM_ASK_LOG/CM_DECIDE_FILE bypass: answers are typed
# through CM_AUTOKEYS_FILE into the real input state machine and graded by
# the shipped comparison in datapoint::ask(). One-word pool (好|good|hǎo):
# block 1 asks form 0 (chi->pinyin); a clean block-1 pass advances the
# word's form, so block 2 asks form 1 (chi->english).
#
# Run A: answers differing only in trailing punctuation ("hao3." and
#        "good!") must be accepted -> two success rows in status1.txt.
# Run B (negative control): "wrong." must be REJECTED (the pass restarts),
#        then "hao3." completes the block; the verdict row is "fail" because
#        1 right + 1 wrong is not a clean pass. Proves that stripping
#        punctuation does not make wrongly-spelled answers pass.
import os, re, shutil, subprocess, time

BIN = "/tmp/opencode/cm_build/questions10_sdl"
REPO = "/home/jgeleji/Documents/chinese_memo"

PASS, FAIL = [], []
def check(name, cond, detail=""):
    (PASS if cond else FAIL).append(name)
    if not cond: print("FAIL:", name, detail)

def setup(d):
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    os.makedirs(d + "/dump")
    for a in ("assets", "data"):
        os.symlink(os.path.join(REPO, a), d + "/" + a)
    os.symlink(REPO + "/assets/NotoSansSC.ttf", d + "/NotoSansSC.ttf")
    open(d + "/union_q.txt", "w").write("好|good|hǎo\n")
    open(d + "/status1.txt", "w").close()
    open(d + "/keys.txt", "w").close()

def screen_text(d):
    """all frame dumps concatenated: the app's std::cout goes into the screen
    model, not the process stdout, so the drawn frames are the observation
    channel for verdict text."""
    out = []
    for f in sorted(os.listdir(d + "/dump")):
        if f.endswith(".txt"):
            out.append(open(d + "/dump/" + f, errors="replace").read())
    return "\n".join(out)

def state_seq(d):
    """(seq, keys) of the latest WAIT marker, or None."""
    try: s = open(d + "/state.txt").read()
    except OSError: return None
    m = re.search(r"WAIT seq=(\d+) state=(\d+) keys=(\d+)", s)
    return (int(m.group(1)), int(m.group(3))) if m else None

def wait_question(d, after_seq, deadline=25.0):
    """wait until the engine sits at a question's input wait: keys drained
    and a WAIT marker newer than after_seq. Mid-answer markers carry
    keys>=1, so the first keys==0 marker past after_seq is the next
    question's wait (block settles, recap and the auto-continued pause in
    between write no markers)."""
    end = time.time() + deadline
    while time.time() < end:
        st = state_seq(d)
        if st and st[0] > after_seq and st[1] == 0:
            return st[0]
        time.sleep(0.03)
    raise RuntimeError("no question wait after seq %d" % after_seq)

def run(d, answers, block_max):
    env = dict(os.environ, SDL_VIDEODRIVER="dummy",
               CM_AUTOKEYS_FILE=d + "/keys.txt", CM_STATE_FILE=d + "/state.txt",
               CM_DUMP_DIR=d + "/dump", CM_BLOCK_MAX=str(block_max))
    p = subprocess.Popen([BIN], cwd=d, env=env,
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    seq = -1
    try:
        for a in answers:
            seq = wait_question(d, seq)
            with open(d + "/keys.txt", "a") as kf:   # one small write
                kf.write(a)
        p.wait(timeout=30)
    finally:
        if p.poll() is None: p.kill()

def rows(d):
    out = []
    for line in open(d + "/status1.txt"):
        t = line.rstrip("\n").split("|")
        if len(t) >= 7: out.append(t)
    return out

# ---- run A: punctuation-only differences accepted ----
dA = "/tmp/opencode/punct_e2e/a"
setup(dA)
run(dA, ["hao3.\n\n", "good!\n\n"], 2)
rA = rows(dA)
screenA = screen_text(dA)
# asked column: 2 = PINYIN (form 0), 1 = ENGLISH (form 1)
check("A-two-rows", len(rA) == 2, str(rA))
check("A-both-success", all(t[6] == "success" for t in rA), str(rA))
check("A-forms-then-english", [t[4] for t in rA] == ["2", "1"], str(rA))
check("A-no-wrong", "Wrong answer" not in screenA, screenA[-300:])
check("A-accepted-shown", "Answer accepted!" in screenA, screenA[-300:])

# ---- run B: punctuated wrong answer rejected ----
dB = "/tmp/opencode/punct_e2e/b"
setup(dB)
run(dB, ["wrong.\n\n", "hao3.\n\n"], 1)
rB = rows(dB)
screenB = screen_text(dB)
check("B-one-row", len(rB) == 1, str(rB))
check("B-wrong-rejected", "Wrong answer (wrong.)!" in screenB, screenB[-300:])
check("B-right-accepted", "Answer accepted!" in screenB, screenB[-300:])
check("B-verdict-fail", bool(rB) and rB[0][6] == "fail", str(rB))

print("PASS %d FAIL %d" % (len(PASS), len(FAIL)))
raise SystemExit(1 if FAIL else 0)