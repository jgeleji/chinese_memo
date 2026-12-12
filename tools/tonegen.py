#!/usr/bin/env python3
"""tonegen.py — reference implementation of the pinyin-tones question generator.

Builds tone questions from the word pool:
  1. explicit pinyin in union_q.txt (clean, 1 syllable per char)  -> HIGH confidence
  2. curated word overrides in pinyin_overrides.txt               -> HIGH confidence
  3. per-char composition from write_pinyin.txt + sandhi rules    -> LOW if word
     contains a polyphonic watchlist char (app shows a warning), else HIGH
  4. char missing from table and no override                      -> skipped

Output: word|toneless-pinyin|tone-seq|confidence  (one per line)
Sandhi rules (applied to composed/override base readings, NOT to explicit pinyin):
  不 bù -> bú  before a 4th tone
  一 yī -> yí  before a 4th tone;  yì before 1st/2nd/3rd tones; yī otherwise
"""
import re, sys, os

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)

MARK2PLAIN = {'ā':'a','á':'a','ǎ':'a','à':'a','ē':'e','é':'e','ě':'e','è':'e',
              'ī':'i','í':'i','ǐ':'i','ì':'i','ō':'o','ó':'o','ǒ':'o','ò':'o',
              'ū':'u','ú':'u','ǔ':'u','ù':'u','ǖ':'ü','ǘ':'ü','ǚ':'ü','ǜ':'ü'}
PLAIN2MARK = {
 ('a','1'):'ā',('a','2'):'á',('a','3'):'ǎ',('a','4'):'à',
 ('e','1'):'ē',('e','2'):'é',('e','3'):'ě',('e','4'):'è',
 ('i','1'):'ī',('i','2'):'í',('i','3'):'ǐ',('i','4'):'ì',
 ('o','1'):'ō',('o','2'):'ó',('o','3'):'ǒ',('o','4'):'ò',
 ('u','1'):'ū',('u','2'):'ú',('u','3'):'ǔ',('u','4'):'ù',
 ('ü','1'):'ǖ',('ü','2'):'ǘ',('ü','3'):'ǚ',('ü','4'):'ǜ',
}
MARK2TONE = {}
for (v,t),m in PLAIN2MARK.items():
    MARK2TONE[m] = t

# Polyphonic watchlist: chars whose reading depends on word context.
# Words containing these WITHOUT an explicit-pinyin/override entry are LOW
# confidence and get a warning in the app.
WATCH = set('行长乐重干弹好少难为还都了着得地只当便参藏曾差待系巷要折挣磨宁曲圈什盛识似宿鲜相省石率强切背数提吐尾厦纤削邪血叶饮应晕与')

def tone_of_syl(syl):
    """tone digit of a (marked) pinyin syllable; 5 = neutral."""
    for c in syl:
        if c in MARK2TONE:
            return MARK2TONE[c]
    return '5'

def strip_tones(syl):
    return ''.join(MARK2PLAIN.get(c, c) for c in syl)

def apply_mark(plain_syl, tone):
    """put tone mark on plain syllable -> marked syllable (tone 5 = plain)."""
    if tone == '5':
        return plain_syl
    p = plain_syl
    if 'a' in p:   i = p.index('a')
    elif 'e' in p: i = p.index('e')
    elif 'o' in p: i = p.index('o')
    elif 'i' in p and 'u' in p: i = max(p.index('i'), p.index('u'))
    elif 'i' in p: i = p.index('i')
    elif 'u' in p: i = p.index('u')
    elif 'ü' in p: i = p.index('ü')
    else: return plain_syl
    return p[:i] + PLAIN2MARK[(p[i], tone)] + p[i+1:]

def load_table(path):
    tbl = {}
    with open(path, encoding='utf-8') as f:
        for line in f:
            line = line.rstrip('\n')
            if not line.strip():
                continue
            p = line.split('\t')
            if len(p) >= 2:
                tbl[p[0].strip()] = p[1].strip()
    return tbl

def load_overrides(path):
    """lexicon: key -> list of marked syllables (neutral = no tone mark).
    Sandhi (一/不) is applied after substitution, so values use base tones."""
    ov = {}
    if not os.path.exists(path):
        return ov
    with open(path, encoding='utf-8') as f:
        for line in f:
            line = line.rstrip('\n')
            if not line.strip() or line.startswith('#'):
                continue
            p = line.split('|')
            if len(p) >= 2:
                syls = p[1].split()
                if syls:
                    ov[p[0].strip()] = syls
    return ov

def sandhi(base_syls):
    """apply 一/不 tone sandhi to a list of base syllables. returns (syls, tones)."""
    tones = [tone_of_syl(s) for s in base_syls]
    out = list(base_syls)
    for i, s in enumerate(base_syls):
        plain = strip_tones(s)
        if plain == 'bu' and tones[i] == '4' and i + 1 < len(tones) and tones[i+1] == '4':
            out[i] = apply_mark(plain, '2')
        elif plain == 'yi' and tones[i] == '1':
            if i + 1 < len(tones):
                nt = tones[i+1]
                if nt == '4':
                    out[i] = apply_mark(plain, '2')
                elif nt in ('1','2','3'):
                    out[i] = apply_mark(plain, '4')
            # else: 一 alone / at end -> stays yī
    return out, [tone_of_syl(s) for s in out]

def clean_explicit(chi, pin):
    """explicit pinyin usable as-is?  space-separated, 1 syllable per char, pure letters."""
    syls = [s for s in pin.split() if s]
    if len(syls) != len(chi):
        return None
    for s in syls:
        if not re.fullmatch(r"[A-Za-zāēīōūǖáéíóúǘǎǐǒǔǚàèìòùǜ]+", s):
            return None
    return syls

def eligible(chi):
    """word-level entries only: 1-6 pure CJK chars."""
    return bool(re.fullmatch(r"[\u4e00-\u9fff]{1,6}", chi))

def load_confirmed(path):
    """set of words whose composed (table+sandhi) reading is verified correct.
    These are promoted to HIGH even if they contain a watchlist char."""
    conf = set()
    if not os.path.exists(path):
        return conf
    with open(path, encoding='utf-8') as f:
        for line in f:
            line = line.strip()
            if line and not line.startswith('#'):
                conf.add(line)
    return conf

def compose(chi, tbl, lex):
    """Greedy longest-match substitution of lexicon keys over per-char table.
    Returns (syls, mask) where mask[i]=True if char i came from the lexicon,
    or None if some char has neither a lexicon key nor a table entry."""
    syls = []
    mask = []
    i = 0
    n = len(chi)
    maxkey = max((len(k) for k in lex), default=0)
    while i < n:
        matched = False
        for L in range(min(maxkey, n - i), 0, -1):
            key = chi[i:i+L]
            if key in lex:
                sub = lex[key]
                if len(sub) == L:          # keep 1 char == 1 syllable alignment
                    syls.extend(sub)
                    mask.extend([True] * L)
                    i += L
                    matched = True
                    break
        if matched:
            continue
        c = chi[i]
        if c in tbl:
            syls.append(tbl[c])
            mask.append(False)
            i += 1
        else:
            return None
    return syls, mask

def build(union_path, table_path, override_path, confirmed_path):
    tbl = load_table(table_path)
    lex = load_overrides(override_path)
    confirmed = load_confirmed(confirmed_path)
    rows = []          # (chi, toneless_pinyin, tone_seq, conf, source)
    skipped = []
    with open(union_path, encoding='utf-8') as f:
        for line in f:
            line = line.rstrip('\n')
            if not line.strip():
                continue
            p = line.split('|')
            chi = p[0].strip()
            pin = p[2].strip() if len(p) >= 3 else ''
            if not eligible(chi):
                skipped.append((chi, 'not-word-level'))
                continue
            # 1) explicit pinyin in union_q (clean, 1 syllable per char)
            syls = clean_explicit(chi, pin) if pin else None
            if syls:
                rows.append((chi, ' '.join(strip_tones(s) for s in syls),
                             ''.join(tone_of_syl(s) for s in syls), 'HIGH', 'explicit'))
                continue
            # 2) lexicon composition (greedy longest-match) + per-char fallback
            res = compose(chi, tbl, lex)
            if res is None:
                skipped.append((chi, 'missing-char'))
                continue
            syls, mask = res
            s2, tones = sandhi(syls)
            # LOW iff a watchlist char was filled from the table (not lexicon)
            # and the whole word is not on the confirmed list.
            low = (chi not in confirmed) and any(
                chi[i] in WATCH and not mask[i] for i in range(len(chi)))
            conf = 'LOW' if low else 'HIGH'
            src = 'lexicon' if any(mask) else 'composed'
            rows.append((chi, ' '.join(strip_tones(s) for s in s2),
                         ''.join(tones), conf, src))
            continue
    return rows, skipped

def main():
    union = os.path.join(ROOT, 'union_q.txt')
    table = os.path.join(ROOT, 'write_pinyin.txt')
    ovfile = os.path.join(ROOT, 'pinyin_overrides.txt')
    confile = os.path.join(ROOT, 'pinyin_confirmed.txt')
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, 'tones_generated.txt')
    rows, skipped = build(union, table, ovfile, confile)
    with open(out, 'w', encoding='utf-8') as f:
        for chi, tp, ts, conf, src in rows:
            f.write(f"{chi}|{tp}|{ts}|{conf}|{src}\n")
    from collections import Counter
    c = Counter((conf, src) for _,_,_,conf,src in rows)
    print(f"questions: {len(rows)}  skipped: {len(skipped)}  -> {out}")
    for k, v in sorted(c.items()):
        print(f"  {k[0]:4s} {k[1]:9s}: {v}")
    low = [(chi,tp,ts) for chi,tp,ts,conf,src in rows if conf=='LOW']
    if low:
        print(f"\nLOW-confidence (need curation or warning), first 40 of {len(low)}:")
        for chi,tp,ts in low[:40]:
            print(f"  {chi}  {tp}  [{ts}]")
    miss = [chi for chi,r in skipped if r=='missing-char']
    if miss:
        print(f"\nmissing-char skips ({len(miss)}): {' '.join(miss[:30])}")

if __name__ == '__main__':
    main()