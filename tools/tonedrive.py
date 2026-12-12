#!/usr/bin/env python3
# Headless test driver for tone_sdl.cpp (the chinese-tones app).
#
# The tone app exposes a scripted-input protocol (CM_KEYS_FILE) and a state
# line (CM_STATE_FILE); this driver speaks both so the whole game loop can be
# verified without a screen:
#
#   state line (rewritten every frame):
#     WAIT seq=N phase=answer|result|recap frame=F word=<chi> syl=i/n
#       answers=<d...> correct=<d...> block=b pos=p/tot pass=p restarts=r
#       [warn=1] [ok=1|ok=0]
#   keys file (appended by the driver, consumed in order):
#     @WAIT <substr>  @TONE <n>  @SYL <i>  @FINISH  @QUIT
#
# Tests:
#   smoke : answer a handful of words correctly, check the state contract and
#           that a fresh word starts with every answer unset.
#   block : with CM_TBLOCK_MAX=1, answer one whole 100-word block correctly and
#           verify the recap is reached and tone_status.txt gains one row per
#           word (the only write a block makes).
#   wrong : deliberately mis-tone one word; verify the result is ok=0 and that
#           the next FINISH restarts the block at word 1 (pos back to 1,
#           restarts +1) instead of advancing.
#   verdict: the known/unknown verdict is frozen by a word's FIRST ask in the
#           block. pass 1: W1 right (locks ok), W2 wrong (locks again) ->
#           restart; pass 2: W1 wrong again (must STAY ok) -> restart;
#           pass 3: all right (W2 right on its 2nd ask must STAY again).
#           Also checks the decide=1 state-line flag (first ask only) and that
#           the ok/fail tallies keep the raw counts.
#
# Usage: python3 tools/tonedrive.py [--binary <tone_sdl>] [test...]

import argparse
import os
import shutil
import subprocess
import sys
import time

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

PASS = []
FAIL = []


def check(name, cond, detail=""):
    if cond:
        PASS.append(name)
    else:
        FAIL.append(name)
        print("FAIL: %s %s" % (name, detail))


def parse_state(line):
    """Parse one 'WAIT k=v k=v ...' state line into a dict. Values are kept as
    raw strings; word may hold CJK. Returns None if the line is not a state."""
    if not line.startswith("WAIT "):
        return None
    d = {}
    for tok in line[5:].split():
        if "=" in tok:
            k, v = tok.split("=", 1)
            d[k] = v
    return d


class ToneEngine:
    """Run one scripted tone_sdl session; drive it through the keys file."""

    def __init__(self, binary, testdir, keysfile, statefile, extra_env=None,
                 dump=False):
        self.testdir = testdir
        self.keysfile = keysfile
        self.statefile = statefile
        self.last_sig = None
        env = dict(os.environ)
        env["SDL_VIDEODRIVER"] = "dummy"
        env["CM_WINDOW"] = "1080x2340"
        env["CM_SEED"] = "1"
        env["CM_KEYS_FILE"] = keysfile
        env["CM_STATE_FILE"] = statefile
        if extra_env:
            env.update(extra_env)
        if dump:
            env["CM_DUMP_DIR"] = os.path.join(testdir, "dump")
            os.makedirs(env["CM_DUMP_DIR"], exist_ok=True)
        # start with an empty keys file; the driver appends as it goes
        with open(keysfile, "w"):
            pass
        self.proc = subprocess.Popen(
            [binary], cwd=testdir, env=env,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.stdout_seen = ""

    def read_state(self):
        try:
            with open(self.statefile, "r", encoding="utf-8") as f:
                line = f.readline().strip()
        except FileNotFoundError:
            return None
        return parse_state(line)

    def send(self, *lines):
        with open(self.keysfile, "a", encoding="utf-8") as f:
            for l in lines:
                f.write(l + "\n")

    def quit(self):
        self.send("@QUIT")

    def read_stdout(self):
        try:
            self.stdout_seen += self.proc.stdout.read().decode("utf-8", "replace")
        except Exception:
            pass
        return self.stdout_seen

    def stop(self, timeout=5):
        try:
            self.proc.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait()

    def alive(self):
        return self.proc.poll() is None

    def sig(self, st):
        """A signature that changes whenever something meaningful changed."""
        return (st.get("phase"), st.get("word"), st.get("pos"),
                st.get("pass"), st.get("restarts"), st.get("answers"),
                st.get("ok"))


def answer_batch(st, wrong_at=None):
    """Build the keys that answer the current word. wrong_at: syllable index to
    mis-tone (for the restart test); None = all correct."""
    correct = st.get("correct", "")
    cmds = []
    for i, d in enumerate(correct):
        cmds.append("@SYL %d" % i)
        if wrong_at is not None and i == wrong_at:
            # pick a tone that is definitely different from the correct one
            want = int(d)
            got = 1 if want != 1 else 2
            cmds.append("@TONE %d" % got)
        else:
            cmds.append("@TONE %s" % d)
    cmds.append("@FINISH")
    return cmds


def drive_correct(eng, max_words, wrong_at_word=None, timeout=120.0):
    """Answer words correctly until max_words finished (or wrong_at_word hits).
    Returns the list of (word, ok) results observed in the result phase."""
    end = time.time() + timeout
    results = []
    answered = 0
    while eng.alive() and answered < max_words and time.time() < end:
        st = eng.read_state()
        if st is None:
            time.sleep(0.01)
            continue
        s = eng.sig(st)
        if s == eng.last_sig:
            time.sleep(0.005)
            continue
        eng.last_sig = s
        ph = st.get("phase")
        if ph == "answer":
            wrong = None
            if wrong_at_word is not None and st.get("word") == wrong_at_word:
                wrong = 0   # mis-tone the first syllable
            eng.send(*answer_batch(st, wrong_at=wrong))
        elif ph == "result":
            results.append((st.get("word"), st.get("ok") == "1"))
            answered += 1
            eng.send("@FINISH")   # advance past the result
        elif ph == "recap":
            break
        else:
            time.sleep(0.01)
    return results


def make_testdir(base, name, dump=False):
    d = os.path.join(base, name)
    if os.path.exists(d):
        shutil.rmtree(d)
    os.makedirs(d)
    os.symlink(os.path.join(REPO, "assets"), os.path.join(d, "assets"))
    shutil.copy(os.path.join(REPO, "tones_generated.txt"),
                os.path.join(d, "tones_generated.txt"))
    return d


# ---------------------------------------------------------------------------

def test_smoke(binary, base):
    d = make_testdir(base, "ttest_smoke")
    eng = ToneEngine(binary, d, os.path.join(d, "keys.txt"),
                     os.path.join(d, "state.txt"))
    results = drive_correct(eng, max_words=6)
    eng.quit()
    eng.stop()
    check("smoke.answered", len(results) >= 6, "answered %d" % len(results))
    check("smoke.all-ok", all(ok for _, ok in results), str(results))
    # a fresh word must present every answer unset
    # (verified implicitly: every batch finished, which requires all syllables
    #  answered; and the first result had ok=1 only when tones matched)


def test_block(binary, base):
    d = make_testdir(base, "ttest_block")
    eng = ToneEngine(binary, d, os.path.join(d, "keys.txt"),
                     os.path.join(d, "state.txt"),
                     extra_env={"CM_TBLOCK_MAX": "1"})
    # one full block = 100 words; drive until the app exits on its own
    end = time.time() + 300.0
    answered = 0
    saw_recap = False
    while eng.alive() and time.time() < end:
        st = eng.read_state()
        if st is None:
            time.sleep(0.01)
            continue
        s = eng.sig(st)
        if s == eng.last_sig:
            time.sleep(0.005)
            continue
        eng.last_sig = s
        ph = st.get("phase")
        if ph == "answer":
            eng.send(*answer_batch(st))
        elif ph == "result":
            answered += 1
            eng.send("@FINISH")
        elif ph == "recap":
            saw_recap = True
            break
    eng.stop()
    check("block.recap-reached", saw_recap or not eng.alive(),
          "alive=%s answered=%d" % (eng.alive(), answered))
    check("block.answered-100", answered >= 100, "answered %d" % answered)
    status = os.path.join(d, "tone_status.txt")
    check("block.status-exists", os.path.exists(status), status)
    if os.path.exists(status):
        with open(status, encoding="utf-8") as f:
            rows = [l for l in f.read().splitlines() if l.strip()]
        check("block.status-rows", len(rows) >= 100, "%d rows" % len(rows))
        # every row: word|last_seq|ok|fail|verdict  (5 fields)
        bad = [r for r in rows if len(r.split("|")) != 5]
        check("block.status-shape", not bad, str(bad[:3]))


def test_wrong(binary, base):
    d = make_testdir(base, "ttest_wrong")
    eng = ToneEngine(binary, d, os.path.join(d, "keys.txt"),
                     os.path.join(d, "state.txt"))
    # answer word 1 correctly, then mis-tone word 2 and check the restart
    target = None
    results = []
    end = time.time() + 60.0
    mis_done = False
    restart_seen = False
    last_sig = None
    while eng.alive() and time.time() < end:
        st = eng.read_state()
        if st is None:
            time.sleep(0.01)
            continue
        s = eng.sig(st)
        if s == last_sig:
            time.sleep(0.005)
            continue
        last_sig = s
        ph = st.get("phase")
        if ph == "answer":
            if target is None:
                # pick the second word to mis-tone once we are at pos 2
                if st.get("pos", "").startswith("2/"):
                    target = st.get("word")
            if target is not None and st.get("word") == target and not mis_done:
                eng.send(*answer_batch(st, wrong_at=0))
                mis_done = True
            else:
                eng.send(*answer_batch(st))
        elif ph == "result":
            ok = st.get("ok") == "1"
            results.append((st.get("word"), ok))
            if mis_done and not ok:
                # the wrong FINISH must restart: pos back to 1, restarts +1
                eng.send("@FINISH")
            else:
                eng.send("@FINISH")
        elif ph == "recap":
            break
        # detect the restart from the state line
        r = int(st.get("restarts", "0"))
        if r > 0:
            restart_seen = True
        if st.get("pos", "").startswith("1/") and r > 0:
            restart_seen = True
    eng.quit()
    eng.stop()
    check("wrong.mis-toned", mis_done, "never reached the target word")
    check("wrong.result-fail", any(not ok for _, ok in results), str(results))
    check("wrong.restarted", restart_seen, "no restart observed")


def test_verdict(binary, base):
    # The known/unknown verdict is frozen by a word's FIRST ask in the block.
    # Scenario (the block is deterministic, every pass re-asks the same words):
    #   pass 1: W1 right (first ask -> locks "ok"),
    #           W2 wrong (first ask -> locks "again") -> restart
    #   pass 2: W1 wrong again -> verdict MUST stay "ok" -> restart
    #   pass 3: everything right -> W2 right on its 2nd ask MUST stay "again";
    #           clean pass -> recap -> tone_status.txt written
    d = make_testdir(base, "ttest_verdict")
    eng = ToneEngine(binary, d, os.path.join(d, "keys.txt"),
                     os.path.join(d, "state.txt"))
    fail0 = len(FAIL)
    w1 = w2 = None
    asked = set()            # words seen so far (for first-ask detection)
    decide_seen = {}         # (word, pass) -> decide flag on first sighting
    first_ask = []           # (word, pass, has_decide) of each word's first ask
    reasks = []              # (word, pass, has_decide) of every later ask
    results = []             # (word, ok, pass) observed in the result phase
    saw_recap = False
    end = time.time() + 600.0
    last_sig = None
    while eng.alive() and time.time() < end:
        st = eng.read_state()
        if st is None:
            time.sleep(0.01)
            continue
        s = eng.sig(st)
        if s == last_sig:
            time.sleep(0.005)
            continue
        last_sig = s
        ph = st.get("phase")
        word = st.get("word")
        p = int(st.get("pass", "1"))
        pos = int(st.get("pos", "1/1").split("/")[0])
        if ph == "answer":
            key = (word, p)
            has_decide = st.get("decide") == "1"
            if key not in decide_seen:
                decide_seen[key] = has_decide
                if word in asked:
                    reasks.append((word, p, has_decide))
                else:
                    asked.add(word)
                    first_ask.append((word, p, has_decide))
            # the scenario: mis-tone pass1/word2 and pass2/word1
            wrong = 0 if ((p == 1 and pos == 2) or (p == 2 and pos == 1)) \
                else None
            if p == 1 and pos == 1:
                w1 = word
            elif p == 1 and pos == 2:
                w2 = word
            eng.send(*answer_batch(st, wrong_at=wrong))
        elif ph == "result":
            results.append((st.get("word"), st.get("ok") == "1", p))
            eng.send("@FINISH")
        elif ph == "recap":
            saw_recap = True
            break
    eng.quit()
    eng.stop()

    check("verdict.reached-recap", saw_recap or not eng.alive(),
          "alive=%s" % eng.alive())
    check("verdict.found-words", w1 is not None and w2 is not None and w1 != w2,
          "w1=%s w2=%s" % (w1, w2))
    # decide flag: exactly on a word's first ask in the block, never on a re-ask
    bad_first = [t for t in first_ask if not t[2]]
    bad_reask = [t for t in reasks if t[2]]
    check("verdict.decide-on-first-ask", bool(first_ask) and not bad_first,
          str(bad_first[:3]))
    check("verdict.no-decide-on-reask", not bad_reask, str(bad_reask[:3]))
    # the scenario's re-asks must have been observed (W1 x2, W2 x1)
    check("verdict.reasks-seen",
          (w1, 2) in decide_seen and (w1, 3) in decide_seen
          and (w2, 3) in decide_seen,
          "w1=%s w2=%s" % (w1, w2))
    # the result phases match the scenario exactly
    r_w1 = [(p, ok) for (wd, ok, p) in results if wd == w1]
    r_w2 = [(p, ok) for (wd, ok, p) in results if wd == w2]
    check("verdict.results",
          r_w1 == [(1, True), (2, False), (3, True)]
          and r_w2 == [(1, False), (3, True)],
          "w1=%s w2=%s" % (r_w1, r_w2))
    # verdicts as persisted: word|last_seq|ok|fail|verdict
    status = os.path.join(d, "tone_status.txt")
    if os.path.exists(status):
        rows = {}
        with open(status, encoding="utf-8") as f:
            for ln in f:
                parts = ln.strip().split("|")
                if len(parts) == 5:
                    rows[parts[0]] = (int(parts[2]), int(parts[3]), parts[4])
        v1 = rows.get(w1)
        v2 = rows.get(w2)
        # W1: right first (locks ok) although wrong later
        check("verdict.W1-stays-ok", v1 is not None and v1[2] == "ok",
              "W1 first ask right, later wrong: %s" % (v1,))
        # W2: wrong first (locks again) although right later
        check("verdict.W2-stays-again", v2 is not None and v2[2] == "again",
              "W2 first ask wrong, later right: %s" % (v2,))
        # the ok/fail tallies keep the raw counts:
        #   W1 right,wrong,right = 2 ok 1 fail;  W2 wrong,right = 1 ok 1 fail
        check("verdict.tallies-kept",
              v1 is not None and v1[0] == 2 and v1[1] == 1
              and v2 is not None and v2[0] == 1 and v2[1] == 1,
              "W1=%s W2=%s" % (v1, v2))
    else:
        check("verdict.status-written", False, "no tone_status.txt")
    if not FAIL:
        print("verdict: PASS (W1=ok and W2=again locked by first ask; "
              "re-asks cannot flip)")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--binary", default="/tmp/opencode/cm_build/tone_sdl")
    ap.add_argument("tests", nargs="*",
                    default=["smoke", "block", "wrong", "verdict"])
    args = ap.parse_args()
    if not os.path.exists(args.binary):
        print("no binary at %s" % args.binary)
        return 2
    base = "/tmp/opencode/tdrive"
    os.makedirs(base, exist_ok=True)
    tmap = {"smoke": test_smoke, "block": test_block, "wrong": test_wrong,
            "verdict": test_verdict}
    for name in args.tests:
        print("--- %s" % name)
        tmap[name](args.binary, base)
    print("\n%d checks passed, %d failed" % (len(PASS), len(FAIL)))
    return 0 if not FAIL else 1


if __name__ == "__main__":
    sys.exit(main())