# WORDS.md — the Word Catch app (context doc)

Third app of the chinese_memo family: a **quick-capture list for chinese
words met in the wild**. You meet a proper chinese speaker, try to
communicate, hear a word — and usually you only know **how it sounds**,
not how it is written in any language. Word Catch is where that word
goes during the day; in the evening the real word is worked out on the
computer and added to the study sets.

- Module: `android/appwords/` — a plain **native** Android app (no SDL, no
  NDK; the other two apps are SDL). Package `com.geleji.chinesecatch`,
  launcher label **Word Catch**, APK copy at `~/Downloads/chinese_catch-debug.apk`.
- One activity (`MainActivity.java`): a list of all caught words, a
  `+ add word` button, tap an entry to edit/delete it. The editor has
  five text boxes, exactly the fields a half-known word needs:
  1. **hungarian** — the meaning, or how you would describe it (körülírás)
  2. **pinyin** — how it sounds, as you heard it (pronunciation in your mind)
  3. **chinese** — the characters, only if you know them
  4. **english** — a guess or a gloss, optional
  5. **description** — the situation, the person, anything else
- The app never touches the study sets. It only writes its own files.

## storage (phone side)

- `files/words/words_<yyyy-MM-dd>.txt` — one file per day.
- One entry per line, five TAB-separated fields in this order:
  `hungarian  chinese  english  pinyin  description`.
  Tabs/newlines inside a field are flattened to spaces on save, so the
  format stays one-line-per-entry. Empty fields are empty strings.
- An entry keeps the day it was **caught**, also when edited later; the
  list shows newest day first, newest entry first inside a day.
- Debug builds are debuggable, so the files are reachable with
  `run-as com.geleji.chinesecatch` — same trick as `progress_pull.sh`.
- MIUI may ask for confirmation when installing via adb
  (`INSTALL_FAILED_USER_RESTRICTED`): confirm on the phone or enable
  *Install via USB* in developer options.

## evening workflow (computer side)

1. `./words_pull.sh` — copies every `words_*.txt` from the phone into
   `words/` in the repo. The phone is the **live inbox**; the repo copy
   becomes the **journal** once the entries are resolved (see step 4).
2. Walk the entries with the agent: the hungarian description + the
   pinyin you heard are the clues for the detective work — candidate
   characters, tones, the actual word. Nothing is "resolved" until both
   sides agree.
3. Resolved words are appended to `union_q.txt` (`chinese|english|pinyin`),
   the shared word base of the quiz and the writing app — that is "the
   actual working set". The agent edits union_q.txt; the app does not.
4. Resolved entries are then **removed from the phone list** (decision
   2026-12-07): force-stop the app first so its save cannot clobber the
   change, then delete the finished day's file(s) from the phone:
   `adb shell am force-stop com.geleji.chinesecatch` +
   `adb shell "run-as com.geleji.chinesecatch sh -c 'rm -f files/words/words_<date>.txt'"`
   (quote the whole remote command so the inner quotes survive adb).
   The repo `words/` directory keeps the pulled copies — that is the
   journal of meetings; the phone list is only the pending inbox.

## test / debug notes

- No driver scripts (yet): the app is pure UI + file IO; verify by hand
  or with `adb exec-out run-as com.geleji.chinesecatch cat files/words/...`.
- Build: `cd android && gradle :appwords:assembleDebug` (no asset sync
  needed — the app ships no data).
- The list is intentionally dumb: no search, no tags, no sync. If it ever
  grows, keep it dumb — the resolution happens on the computer, not here.