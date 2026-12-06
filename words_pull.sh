#!/bin/bash
# Pull the captured words (Word Catch app) from the phone into words/ in the
# repo. One file per day: words_<yyyy-MM-dd>.txt, tab-separated fields
# hungarian / chinese / english / pinyin / description, one entry per line.
# Evening workflow: resolve each entry on the computer (the hungarian note +
# the pinyin you heard are the clues), then add the real word to union_q.txt
# - see WORDS.md.
#
# usage: ./words_pull.sh
set -e
ADB=${ADB:-$HOME/android-sdk/platform-tools/adb}
PKG=com.geleji.chinesecatch
mkdir -p words
names=$($ADB exec-out "run-as $PKG ls files/words" 2>/dev/null || true)
if [ -z "$names" ]; then
	echo "no words/ directory on the phone yet (open Word Catch once, or it has no entries)" >&2
	exit 1
fi
n=0
for f in $names; do
	case "$f" in
	words_*.txt)
		$ADB exec-out "run-as $PKG cat files/words/$f" > "words/$f"
		n=$((n + 1))
		;;
	esac
done
echo "pulled $n file(s) -> words/"
ls -la words/ | tail -n +2