// ---------------------------------------------------------------------------
// chinese tones - pinyin tone practice (SDL2, Android + desktop)
//
// A word is shown as TONELESS pinyin (plus the hanzi as context; the data
// file carries no english). The learner taps a tone (1 2 3 4, 5 = neutral)
// for EVERY syllable,
// then hits FINISH, which grades the whole word at once - there is no
// per-tap feedback while answering. A red marker shows the syllable that a
// tone tap will be applied to; tapping a syllable box jumps the marker there.
//
// Block mode (the only mode): TONE_BLOCK_SIZE words at a time, chosen the way
// the quiz app's block-of-15 chooses - ~30% fresh words (shortest first) and
// the rest the ones most due (wrong last time first, then least recently
// asked). A wrong FINISH restarts the block at question 1; the block ends on
// one clean pass. tone_status.txt is written ONLY then, one row per word, an
// interrupted block leaves no trace. This mirrors questions.cpp's
// ask_gap_block15 and write_sdl.cpp's block engine.
//
// KNOWN/UNKNOWN VERDICT: the FIRST ask of a word in the block freezes it -
// right the first time = known ("ok"), wrong the first time = unknown
// ("again"). Later asks in the same block (after a restart) are tallied but
// CANNOT flip the verdict. While the current question is that deciding ask,
// a red square + "this one counts" is drawn top-right (state line: decide=1).
//
// Data files (in the working directory):
//   tones_generated.txt  word|toneless pinyin|tone digits|conf|source
//                        (produced by tools/tonegen.py; conf LOW => the word
//                        carries a reading warning)
//   tone_status.txt      progress: word|last_seq|ok|fail|verdict rows
//
// Headless test hooks (env, same spirit as the other SDL apps):
//   CM_WINDOW=WxH        desktop window size
//   CM_SEED=N            deterministic block order
//   CM_STATE_FILE=f      rewritten every frame with one state line (see below)
//   CM_KEYS_FILE=f       script lines appended by the driver, consumed in
//     order, one pending command at a time:
//       @WAIT <substr>   stall until the state line contains <substr>
//       @TAP x,y         synthetic tap at window pixels
//       @TONE <n>        tap tone button n (1..5) - same code path as a finger
//       @SYL <i>         tap syllable box i (0-based)
//       @FINISH          tap the FINISH button
//       @QUIT            flush final state and exit
//   CM_DUMP_DIR=d        dumps frame%03d.png + .txt (state line + notes)
//   CM_MAXFRAMES=n       stop after n dumped frames
//   CM_TBLOCK_MAX=n      quit after n completed blocks (driver contract)
//   State line:
//     WAIT seq=N phase=answer|result|recap frame=F word=<chi> syl=<i>/<n>
//       answers=<d...> correct=<d...> block=<b> pos=<p>/<tot> pass=<p>
//       restarts=<r> [warn=1] [decide=1] [ok=1|ok=0]
// ---------------------------------------------------------------------------

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <random>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <unistd.h>          // getline()/ssize_t, also present on the NDK

#include <SDL.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

// colors are 0xAARRGGBB, exactly as the ARGB8888 framebuffer holds them
static const Uint32 COL_BG     = 0xFF0C0C10u;
static const Uint32 COL_PANEL  = 0xFF16161Cu;
static const Uint32 COL_TEXT   = 0xFFE1E1DCu;
static const Uint32 COL_DIM    = 0xFF8A8A92u;
static const Uint32 COL_OK     = 0xFF66BB6Au;
static const Uint32 COL_FAIL   = 0xFFEF5350u;
static const Uint32 COL_BTN    = 0xFF1E1E28u;
static const Uint32 COL_BTNBRD = 0xFF44444Eu;
static const Uint32 COL_ACCENT = 0xFFFFA726u;
static const Uint32 COL_CUR    = 0xFFEF5350u;   // red marker on current syllable
static const Uint32 COL_SYLABG = 0xFF1A1A22u;
static const Uint32 COL_DONE   = 0xFF2E4A2Eu;   // answered syllable background

// ---------------------------------------------------------------------------
// framebuffer
// ---------------------------------------------------------------------------

static SDL_Window* g_window = nullptr;
static SDL_Renderer* g_renderer = nullptr;
static SDL_Texture* g_texture = nullptr;
static Uint32* g_pixels = nullptr;
static int g_w = 0, g_h = 0;
static int g_dump_counter = 0;

static stbtt_fontinfo g_font;
static std::vector<unsigned char> g_fontdata;
static bool g_font_ok = false;

static SDL_Rect g_damage;          // what the frame being built touches
static SDL_Rect g_prev_damage;     // what is currently visible on screen
static bool g_full_repaint = true;

static void mark_dirty(int x0, int y0, int x1, int y1)
{
	if(x0 < 0) x0 = 0;
	if(y0 < 0) y0 = 0;
	if(x1 > g_w) x1 = g_w;
	if(y1 > g_h) y1 = g_h;
	if(x0 >= x1 || y0 >= y1) return;
	if(g_damage.w <= 0)
	{
		g_damage.x = x0; g_damage.y = y0; g_damage.w = x1 - x0; g_damage.h = y1 - y0;
		return;
	}
	int rx1 = g_damage.x + g_damage.w, ry1 = g_damage.y + g_damage.h;
	if(x0 < g_damage.x) g_damage.x = x0;
	if(y0 < g_damage.y) g_damage.y = y0;
	if(x1 > rx1) rx1 = x1;
	if(y1 > ry1) ry1 = y1;
	g_damage.w = rx1 - g_damage.x;
	g_damage.h = ry1 - g_damage.y;
}

static void fill_rect(int x, int y, int w, int h, Uint32 color)
{
	if(w <= 0 || h <= 0) return;
	int x0 = std::max(0, x), y0 = std::max(0, y);
	int x1 = std::min(g_w, x + w), y1 = std::min(g_h, y + h);
	if(x0 >= x1 || y0 >= y1) return;
	for(int yy = y0; yy < y1; ++yy)
		std::fill_n(g_pixels + (size_t)yy * g_w + x0, x1 - x0, color);
	mark_dirty(x0, y0, x1, y1);
}

static void draw_rect_border(int x, int y, int w, int h, int t, Uint32 color)
{
	fill_rect(x, y, w, t, color);                 // top
	fill_rect(x, y + h - t, w, t, color);         // bottom
	fill_rect(x, y, t, h, color);                 // left
	fill_rect(x + w - t, y, t, h, color);         // right
}

// ---------------------------------------------------------------------------
// utf8
// ---------------------------------------------------------------------------

static const unsigned char* utf8_next(const unsigned char* p, const unsigned char* end, unsigned int& cp)
{
	if(p >= end) { cp = 0; return end; }
	unsigned char c = *p;
	if(c < 0x80) { cp = c; return p + 1; }
	if((c & 0xE0) == 0xC0 && p + 1 < end) { cp = ((unsigned)(c & 0x1F) << 6) | (p[1] & 0x3F); return p + 2; }
	if((c & 0xF0) == 0xE0 && p + 2 < end) { cp = ((unsigned)(c & 0x0F) << 12) | ((unsigned)(p[1] & 0x3F) << 6) | (p[2] & 0x3F); return p + 3; }
	if((c & 0xF8) == 0xF0 && p + 3 < end) { cp = ((unsigned)(c & 0x07) << 18) | ((unsigned)(p[1] & 0x3F) << 12) | ((unsigned)(p[2] & 0x3F) << 6) | (p[3] & 0x3F); return p + 4; }
	cp = 0xFFFD;
	return p + 1;
}

static std::vector<std::string> utf8_chars(const std::string& s)
{
	std::vector<std::string> out;
	const unsigned char* p = (const unsigned char*)s.data();
	const unsigned char* e = p + s.size();
	while(p < e)
	{
		unsigned int cp;
		const unsigned char* q = utf8_next(p, e, cp);
		if(cp == 0) break;
		out.push_back(std::string((const char*)p, (size_t)(q - p)));
		p = q;
	}
	return out;
}

// ---------------------------------------------------------------------------
// font + glyph atlas (same packer as write_sdl.cpp / input_sdl2.cpp)
// ---------------------------------------------------------------------------

struct Glyph
{
	int x0, y0;      // position of the bitmap inside the atlas
	int w, h;        // bitmap size (may be 0 for whitespace)
	int xoff, yoff;  // offset of the bitmap from the pen position
	int advance;     // pen advance in pixels
};

struct GlyphCache
{
	int px;
	int w, h;
	std::vector<unsigned char> bmp;
	int cursor_x, cursor_y, row_h;
	float scale;
	stbtt_fontinfo* font;
	std::unordered_map<unsigned int, Glyph> glyphs;
	std::unordered_set<unsigned int> missing;
	std::vector<unsigned int> order;

	GlyphCache() : px(0), w(0), h(0), cursor_x(0), cursor_y(0), row_h(0), scale(0.0f), font(NULL) {}

	bool init(int pixels, int aw, int ah)
	{
		px = pixels;
		w = aw; h = ah;
		cursor_x = 0; cursor_y = 0; row_h = 0;
		scale = stbtt_ScaleForPixelHeight(font, (float)px);
		bmp.assign((size_t)w * h, 0);
		return true;
	}

	bool alloc_slot(int gw, int gh, int& x, int& y)
	{
		if(gw > w || gh > h) return false;
		if(cursor_x + gw > w) { cursor_x = 0; cursor_y += row_h; row_h = 0; }
		if(cursor_y + gh > h) return false;
		x = cursor_x; y = cursor_y;
		cursor_x += gw + 1;
		if(gh + 1 > row_h) row_h = gh + 1;
		return true;
	}

	bool bake(unsigned int cp)
	{
		if(stbtt_FindGlyphIndex(font, (int)cp) == 0 && cp != ' ')
		{
			missing.insert(cp);
			return false;
		}
		int adv = 0, lsb = 0;
		stbtt_GetCodepointHMetrics(font, (int)cp, &adv, &lsb);

		int bw = 0, bh = 0, bxoff = 0, byoff = 0;
		unsigned char* bits = stbtt_GetCodepointBitmapSubpixel(
			font, scale, scale, 0.0f, 0.0f, (int)cp, &bw, &bh, &bxoff, &byoff);

		Glyph g;
		g.xoff = bxoff; g.yoff = byoff;
		g.advance = (int)((float)adv * scale + 0.5f);
		g.w = bw; g.h = bh;
		g.x0 = 0; g.y0 = 0;
		bool ok = true;
		if(bw > 0 && bh > 0)
		{
			if(!alloc_slot(bw, bh, g.x0, g.y0))
			{
				if(bits) STBTT_free(bits, NULL);
				return false;
			}
			for(int y = 0; y < bh; ++y)
				memcpy(&bmp[(size_t)(g.y0 + y) * w + g.x0], bits + (size_t)y * bw, bw);
		}
		if(bits) STBTT_free(bits, NULL);
		glyphs[cp] = g;
		order.push_back(cp);
		return ok;
	}

	bool grow()
	{
		int nw = w * 2, nh = h * 2;
		if(nw > 4096 || nh > 4096) return false;
		std::vector<unsigned int> old = order;
		glyphs.clear();
		order.clear();
		w = nw; h = nh;
		cursor_x = 0; cursor_y = 0; row_h = 0;
		bmp.assign((size_t)w * h, 0);
		for(size_t i = 0; i < old.size(); ++i) bake(old[i]);
		return true;
	}

	const Glyph* get(unsigned int cp)
	{
		std::unordered_map<unsigned int, Glyph>::iterator it = glyphs.find(cp);
		if(it != glyphs.end()) return &it->second;
		if(missing.find(cp) != missing.end()) return NULL;
		for(int attempt = 0; attempt < 4; ++attempt)
		{
			if(bake(cp)) return &glyphs[cp];
			if(missing.find(cp) != missing.end()) return NULL;
			if(!grow())
			{
				missing.insert(cp);
				return NULL;
			}
		}
		missing.insert(cp);
		return NULL;
	}
};

static std::unordered_map<int, GlyphCache> g_caches;

static GlyphCache* cache_for(int px)
{
	if(px < 6) px = 6;
	std::unordered_map<int, GlyphCache>::iterator it = g_caches.find(px);
	if(it != g_caches.end()) return &it->second;
	GlyphCache c;
	c.font = &g_font;
	c.init(px, std::max(256, px * 8), std::max(256, px * 8));
	g_caches[px] = c;
	return &g_caches[px];
}

static float font_baseline(int px) { return (float)px * 1.0f; }

static double measure_range(GlyphCache* gc, const std::string& text, size_t begin, size_t end, int px)
{
	double total = 0.0;
	const unsigned char* p = (const unsigned char*)text.data() + begin;
	const unsigned char* e = (const unsigned char*)text.data() + end;
	while(p < e)
	{
		unsigned int cp;
		const unsigned char* q = utf8_next(p, e, cp);
		if(cp == 0) break;
		const Glyph* g = gc->get(cp);
		if(g) total += (double)g->advance;
		else total += (double)px * 0.5;
		p = q;
	}
	return total;
}

// ---------------------------------------------------------------------------
// text drawing
// ---------------------------------------------------------------------------

struct Run { std::string text; Uint32 fg; };

static void blit_runs(const std::vector<Run>& runs, int x, float baseline, int def_px)
{
	int x_cur = x;
	for(size_t i = 0; i < runs.size(); ++i)
	{
		const Run& r = runs[i];
		int px = def_px;
		GlyphCache* gc = cache_for(px);
		if(!gc) continue;
		const unsigned char* p = (const unsigned char*)r.text.data();
		const unsigned char* e = (const unsigned char*)r.text.data() + r.text.size();
		double fx = (double)x_cur;
		while(p < e)
		{
			unsigned int cp;
			const unsigned char* q = utf8_next(p, e, cp);
			if(cp == 0) break;
			const Glyph* gb = gc->get(cp);
			if(gb)
			{
				int gx0 = (int)floor(fx + (double)gb->xoff);
				int gy0 = (int)floor(baseline + (double)gb->yoff);
				int gw = gb->w, gh = gb->h;
				for(int row = 0; row < gh; ++row)
				{
					int dy = gy0 + row;
					if(dy < 0 || dy >= g_h) continue;
					const unsigned char* src = &gc->bmp[(size_t)(gb->y0 + row) * gc->w + gb->x0];
					for(int col = 0; col < gw; ++col)
					{
						int dx = gx0 + col;
						if(dx < 0 || dx >= g_w) continue;
						unsigned int cov = src[col];
						if(!cov) continue;
						Uint32* dst = &g_pixels[(size_t)dy * g_w + dx];
						unsigned int a = cov;
						Uint32 f = r.fg;
						Uint32 dr = (*dst) >> 16 & 0xFF, dg = (*dst) >> 8 & 0xFF, db = (*dst) & 0xFF;
						Uint32 fr = f >> 16 & 0xFF, fg2 = f >> 8 & 0xFF, fb = f & 0xFF;
						Uint32 nr = (fr * a + dr * (255 - a)) / 255;
						Uint32 ng = (fg2 * a + dg * (255 - a)) / 255;
						Uint32 nb = (fb * a + db * (255 - a)) / 255;
						*dst = 0xFF000000u | (nr << 16) | (ng << 8) | nb;
					}
				}
				mark_dirty(gx0, gy0, gx0 + gw, gy0 + gh);
				fx += (double)gb->advance;
			}
			else fx += (double)px * 0.5;
			p = q;
		}
		x_cur = (int)floor(fx);
	}
}

static double measure_text(const std::string& text, int px)
{
	GlyphCache* gc = cache_for(px);
	return gc ? measure_range(gc, text, 0, text.size(), px) : 0.0;
}

// draw left-aligned at (x, top-of-line)
static void draw_text(const std::string& text, Uint32 fg, int x, int y_top, int px)
{
	std::vector<Run> runs;
	Run r; r.text = text; r.fg = fg;
	runs.push_back(r);
	blit_runs(runs, x, (float)y_top + font_baseline(px), px);
}

static void draw_text_centered(const std::string& text, Uint32 fg, int cx, int cy, int px)
{
	double w = measure_text(text, px);
	int h = px;
	draw_text(text, fg, (int)(cx - w / 2.0), (int)(cy - h / 2.0), px);
}

// shrink px until the text fits into max_w
static int fit_px(const std::string& text, double max_w, int px)
{
	while(px > 12 && measure_text(text, px) > max_w) px = (int)(px * 0.92);
	return px;
}

// ---------------------------------------------------------------------------
// headless test infra: frame dumps, state line, scripted keys
// ---------------------------------------------------------------------------

static const char* dump_dir(void)
{
	static std::string cached;
	static bool checked = false;
	const char* env = getenv("CM_DUMP_DIR");
	if(env && env[0]) return env;
	if(checked) return cached.empty() ? NULL : cached.c_str();
	checked = true;
	FILE* f = fopen("cm_dump_dir", "rb");
	if(f)
	{
		char buf[400];
		size_t n = fread(buf, 1, sizeof(buf) - 1, f);
		fclose(f);
		while(n > 0 && (buf[n-1] == '\n' || buf[n-1] == '\r' || buf[n-1] == ' ' || buf[n-1] == '\t')) --n;
		buf[n] = 0;
		cached = buf;
	}
	return cached.empty() ? NULL : cached.c_str();
}

static int frame_cap(void)
{
	const char* env = getenv("CM_MAXFRAMES");
	if(env && env[0]) return atoi(env);
	FILE* f = fopen("cm_maxframes", "rb");
	if(!f) return 0;
	char buf[32] = {0};
	size_t n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	return n ? atoi(buf) : 0;
}

static const char* g_statefile = nullptr;
static const char* g_keysfile = nullptr;
static long g_keysfile_pos = 0;
static long g_wait_seq = 0;
static std::string g_wait_for;        // pending @WAIT condition
static bool g_scripted = false;
static std::string g_state_last;      // state line of the last written frame
static std::vector<std::string> g_frame_notes;   // extra explanation lines

static std::string build_state_line(void);       // in the game logic section
void write_status(void);                         // defined with the data files

static void dump_frame(void)
{
	const char* dir = dump_dir();
	if(!dir || !dir[0]) return;
	int cap = frame_cap();
	if(cap > 0 && g_dump_counter >= cap) { write_status(); exit(0); }
	char name[512];
	snprintf(name, sizeof(name), "%s/frame%03d.png", dir, g_dump_counter);
	// the framebuffer is ARGB8888 (memory order B,G,R,A) while PNG wants RGBA
	static std::vector<unsigned char> rgba;
	rgba.resize((size_t)g_w * g_h * 4);
	for(size_t i = 0; i < (size_t)g_w * g_h; ++i)
	{
		Uint32 c = g_pixels[i];
		rgba[i * 4 + 0] = (unsigned char)((c >> 16) & 0xFF);
		rgba[i * 4 + 1] = (unsigned char)((c >> 8) & 0xFF);
		rgba[i * 4 + 2] = (unsigned char)(c & 0xFF);
		rgba[i * 4 + 3] = 0xFF;
	}
	stbi_write_png(name, g_w, g_h, 4, &rgba[0], g_w * 4);
	snprintf(name, sizeof(name), "%s/frame%03d.txt", dir, g_dump_counter);
	FILE* f = fopen(name, "w");
	if(f)
	{
		fprintf(f, "%s\n", g_state_last.c_str());
		for(size_t i = 0; i < g_frame_notes.size(); ++i)
			fprintf(f, "%s\n", g_frame_notes[i].c_str());
		fclose(f);
	}
	++g_dump_counter;
}

// the game logic calls these to feed synthetic input (window pixel coords);
// they run the exact same code path as a real finger
static void inject_tap(int x, int y);
static void inject_tone(int n);
static void inject_syl(int i);
static void inject_finish(void);

static void poll_keys_file(void)
{
	if(!g_keysfile) return;
	if(!g_wait_for.empty())
	{
		// the pending command is a @WAIT: release it when the state matches
		if(g_state_last.find(g_wait_for) != std::string::npos) g_wait_for.clear();
		else return;
	}
	FILE* f = fopen(g_keysfile, "rb");
	if(!f) return;
	fseek(f, g_keysfile_pos, SEEK_SET);
	std::string got;
	int c;
	while((c = fgetc(f)) != EOF) got.push_back((char)c);
	fclose(f);
	if(!got.empty()) g_keysfile_pos += (long)got.size();

	// whole lines wait in a queue: a @WAIT must not discard the lines that
	// were already read past it
	static std::deque<std::string> queue;
	static std::string resid;
	got = resid + got;
	size_t nl = 0;
	for(;;)
	{
		size_t e = got.find('\n', nl);
		if(e == std::string::npos) break;
		queue.push_back(got.substr(nl, e - nl));
		nl = e + 1;
	}
	resid = got.substr(nl);

	while(!queue.empty())
	{
		std::string line = queue.front();
		if(line.compare(0, 6, "@WAIT ") == 0)
		{
			g_wait_for = line.substr(6);
			while(!g_wait_for.empty() && (g_wait_for[0] == ' ' || g_wait_for[0] == '\t'))
				g_wait_for.erase(g_wait_for.begin());
			queue.pop_front();
			if(g_wait_for.empty()) continue;   // empty wait: treat as no-op
			return;                            // one command per poll cycle
		}
		queue.pop_front();
		if(line.compare(0, 5, "@TAP ") == 0)
		{
			int tx = 0, ty = 0;
			if(sscanf(line.c_str() + 5, "%d,%d", &tx, &ty) == 2) inject_tap(tx, ty);
			continue;
		}
		if(line.compare(0, 6, "@TONE ") == 0)
		{
			int n = atoi(line.c_str() + 6);
			inject_tone(n);
			continue;
		}
		if(line.compare(0, 5, "@SYL ") == 0)
		{
			int i = atoi(line.c_str() + 5);
			inject_syl(i);
			continue;
		}
		if(line == "@FINISH")
		{
			inject_finish();
			continue;
		}
		if(line == "@QUIT")
		{
			write_status();                     // never lose progress
			exit(0);
		}
		if(!line.empty() && line[0] != '#')
			fprintf(stderr, "tone_sdl: unknown keys line: %s\n", line.c_str());
	}
}

// ---------------------------------------------------------------------------
// app data: the tone questions and the progress file
// ---------------------------------------------------------------------------

struct ToneWord
{
	std::string chi;          // the hanzi word
	std::string toneless;     // space-separated toneless pinyin
	std::string sylls[8];     // the syllables (max 6 used)
	int nsyl;
	std::string tones;        // correct tone digits, one per syllable
	bool low;                 // LOW confidence => show a reading warning
};

static std::vector<ToneWord> g_words;
static std::unordered_map<std::string, size_t> g_word_index;   // chi -> index

// per-word progress state (loaded from tone_status.txt)
struct ToneState
{
	long long last_seq;    // -1 = never asked
	bool correct;          // verdict of the last time it was asked
	int ok, fail;          // tallies from that block (for the recap display)
};
static std::unordered_map<std::string, ToneState> g_state;

static std::string g_statusfile = "tone_status.txt";

static void load_tones(const char* path)
{
	FILE* f = fopen(path, "rb");
	if(!f) return;
	char line[1024];
	while(fgets(line, sizeof(line), f))
	{
		// strip trailing newline
		size_t L = strlen(line);
		while(L > 0 && (line[L-1] == '\n' || line[L-1] == '\r')) line[--L] = 0;
		if(L == 0) continue;
		// chi|toneless|tones|conf|source
		char* p1 = strchr(line, '|'); if(!p1) continue; *p1 = 0;
		char* p2 = strchr(p1 + 1, '|'); if(!p2) continue; *p2 = 0;
		char* p3 = strchr(p2 + 1, '|'); if(!p3) continue; *p3 = 0;
		char* p4 = strchr(p3 + 1, '|'); if(p4) *p4 = 0;
		std::string chi = line;
		std::string toneless = p1 + 1;
		std::string tones = p2 + 1;
		std::string conf = p3 + 1;
		if(chi.empty()) continue;
		// dedupe by chi (union_q.txt has a few exact duplicate rows)
		if(g_word_index.count(chi)) continue;
		// split toneless into syllables; verify one tone digit per syllable
		ToneWord w;
		w.chi = chi;
		w.toneless = toneless;
		w.tones = tones;
		w.low = (conf == "LOW");
		w.nsyl = 0;
		size_t i = 0;
		while(i < toneless.size() && w.nsyl < 8)
		{
			while(i < toneless.size() && toneless[i] == ' ') ++i;
			size_t j = i;
			while(j < toneless.size() && toneless[j] != ' ') ++j;
			if(j > i) w.sylls[w.nsyl++] = toneless.substr(i, j - i);
			i = j;
		}
		if(w.nsyl == 0 || (int)tones.size() != w.nsyl) continue;   // malformed
		g_word_index[chi] = g_words.size();
		g_words.push_back(w);
	}
	fclose(f);
}

static void load_status(const char* path)
{
	FILE* f = fopen(path, "rb");
	if(!f) return;
	char line[1024];
	while(fgets(line, sizeof(line), f))
	{
		size_t L = strlen(line);
		while(L > 0 && (line[L-1] == '\n' || line[L-1] == '\r')) line[--L] = 0;
		if(L == 0) continue;
		// word|last_seq|ok|fail|verdict
		char* p1 = strchr(line, '|'); if(!p1) continue; *p1 = 0;
		char* p2 = strchr(p1 + 1, '|'); if(!p2) continue; *p2 = 0;
		char* p3 = strchr(p2 + 1, '|'); if(!p3) continue; *p3 = 0;
		char* p4 = strchr(p3 + 1, '|'); if(!p4) continue; *p4 = 0;
		std::string chi = line;
		ToneState st;
		st.last_seq = atoll(p1 + 1);
		st.ok = atoi(p2 + 1);
		st.fail = atoi(p3 + 1);
		st.correct = (strcmp(p4 + 1, "ok") == 0);
		// keep the LAST row for a word (file order = chronological)
		g_state[chi] = st;
	}
	fclose(f);
}

void write_status(void)
{
	// whole-file atomic rewrite: .tmp -> rename, .bak backup of the old file
	FILE* f = fopen((g_statusfile + ".tmp").c_str(), "w");
	if(!f) return;
	for(size_t i = 0; i < g_words.size(); ++i)
	{
		std::unordered_map<std::string, ToneState>::iterator it = g_state.find(g_words[i].chi);
		if(it == g_state.end()) continue;   // never asked: no row
		const ToneState& st = it->second;
		fprintf(f, "%s|%lld|%d|%d|%s\n", g_words[i].chi.c_str(), st.last_seq,
			st.ok, st.fail, st.correct ? "ok" : "again");
	}
	fclose(f);
	remove((g_statusfile + ".bak").c_str());
	rename(g_statusfile.c_str(), (g_statusfile + ".bak").c_str());
	rename((g_statusfile + ".tmp").c_str(), g_statusfile.c_str());
}

// ---------------------------------------------------------------------------
// game state
// ---------------------------------------------------------------------------

enum { PH_ANSWER = 0, PH_RESULT = 1, PH_RECAP = 2 };

static const size_t TONE_BLOCK_SIZE = 100;   // words per block

static std::mt19937 g_rng;

struct BlockItem
{
	size_t wi;          // index into g_words
	int ncorrect, nwrong;
	long long last_ask;
	long long last_good;
	bool first_ok;      // was the FIRST ask in this block correct? this alone
	                    // decides the known/unknown verdict; later asks in the
	                    // same block (after a restart) cannot flip it
};

static std::vector<BlockItem> g_block;
static size_t g_block_pos = 0;      // word within the current pass
static size_t g_pass = 0;           // current pass within the block
static size_t g_block_no = 0;       // completed blocks
static size_t g_restarts = 0;       // wrong-answer restarts so far this block
static long long g_seq = 0;         // global question counter
static bool g_exit_after_recap = false;

static int g_phase = PH_ANSWER;
static size_t g_cur = 0;            // current word (index into g_words)
static std::vector<int> g_answer;   // per-syllable chosen tone, 0 = unset
static int g_cur_syl = 0;           // syllable the tone buttons apply to
static std::vector<char> g_wrong;   // result phase: which syllables were wrong
static bool g_result_ok = false;    // result phase: was the word correct
static Uint32 g_done_until = 0;     // result phase: auto-advance tick
static std::string g_fb;            // transient feedback line
static Uint32 g_fb_col = COL_DIM;
static Uint32 g_fb_until = 0;

static size_t g_tblock_limit = 0;   // CM_TBLOCK_MAX test hook

static const ToneWord& cur_word(void) { return g_words[g_cur]; }

static void set_fb(const std::string& msg, Uint32 col, unsigned ms)
{
	g_fb = msg;
	g_fb_col = col;
	g_fb_until = SDL_GetTicks() + ms;
}

// ---------------------------------------------------------------------------
// block engine (mirrors questions.cpp ask_gap_block15 selection)
// ---------------------------------------------------------------------------

static void build_block(void)
{
	// fresh = never asked, sorted by increasing complexity (fewest syllables
	// first, data order on ties). seen = everything with a status row.
	std::vector<size_t> fresh, seen;
	for(size_t i = 0; i < g_words.size(); ++i)
	{
		std::unordered_map<std::string, ToneState>::iterator it =
			g_state.find(g_words[i].chi);
		if(it == g_state.end() || it->second.last_seq < 0) fresh.push_back(i);
		else seen.push_back(i);
	}
	std::stable_sort(fresh.begin(), fresh.end(), [] (size_t a, size_t b)
		{ return g_words[a].nsyl < g_words[b].nsyl; });

	// argmin over seen: wrong-last-time first (due now), then least recently
	// asked first - exactly the "most overdue comes back" intent
	auto due_first = [] (const ToneState& a, const ToneState& b)
		{ return a.correct != b.correct ? !a.correct
			: a.last_seq < b.last_seq; };   // a is picked before b?
	size_t seen_total = seen.size();
	std::vector<size_t> blk;
	std::unordered_set<size_t> in_blk;
	size_t bslots = 0, bnew = 0;
	size_t fi = 0;

	while(blk.size() < TONE_BLOCK_SIZE)
	{
		++bslots;
		bool take_new = fi < fresh.size()
			&& (seen_total == 0 || 10 * (bnew + 1) <= 3 * bslots);
		if(take_new)
		{
			size_t w = fresh[fi++];
			++bnew;
			in_blk.insert(w);
			blk.push_back(w);
			continue;
		}
		bool any = false;
		size_t best = 0;
		ToneState bestw{0, false, 0, 0};
		for(size_t k = 0; k < seen.size(); ++k)
		{
			size_t w = seen[k];
			if(in_blk.count(w)) continue;
			std::unordered_map<std::string, ToneState>::iterator it =
				g_state.find(g_words[w].chi);
			if(it == g_state.end()) continue;
			const ToneState& st = it->second;
			if(!any || due_first(st, bestw))
			{
				any = true;
				best = w;
				bestw = st;
			}
		}
		if(!any) break;   // pool smaller than a block: drill what is left
		in_blk.insert(best);
		blk.push_back(best);
	}

	g_block.clear();
	for(size_t i = 0; i < blk.size(); ++i)
	{
		BlockItem it;
		it.wi = blk[i];
		it.ncorrect = it.nwrong = 0;
		it.last_ask = it.last_good = -1;
		it.first_ok = false;
		g_block.push_back(it);
	}
	g_block_pos = 0;
	g_pass = 0;
	g_restarts = 0;
	fprintf(stderr, "tblock no=%zu words=%zu new=%zu\n",
		g_block_no + 1, g_block.size(), bnew);
}

static void load_word_into_play(size_t wi)
{
	g_cur = wi;
	const ToneWord& w = g_words[wi];
	g_answer.assign(w.nsyl, 0);
	g_wrong.assign(w.nsyl, 0);
	g_cur_syl = 0;
	g_result_ok = false;
	g_fb.clear();
}

static void finish_block(void);   // defined below; called when a block ends

static void next_word(void)
{
	if(g_block_pos >= g_block.size())
	{
		// one clean pass finished: settle the block (writes the status)
		finish_block();
		return;
	}
	load_word_into_play(g_block[g_block_pos].wi);
	g_phase = PH_ANSWER;
}

static void finish_block(void)
{
	++g_block_no;
	size_t nweak = 0;
	// one tally per word, applied in ONE write: the known/unknown verdict is
	// the result of the word's FIRST ask in this block (first_ok); later asks
	// only feed the ok/fail tallies
	for(size_t i = 0; i < g_block.size(); ++i)
	{
		BlockItem& it = g_block[i];
		ToneState& st = g_state[g_words[it.wi].chi];
		bool ok = it.first_ok;
		st.last_seq = it.last_ask;
		st.correct = ok;
		st.ok = it.ncorrect;
		st.fail = it.nwrong;
		if(!ok) ++nweak;
		fprintf(stderr, "TRECAP|%s|%s|%s|%d/%d\n", g_words[it.wi].chi.c_str(),
			g_words[it.wi].tones.c_str(), ok ? "ok" : "again",
			it.ncorrect, it.ncorrect + it.nwrong);
	}
	write_status();   // the ONLY status write a block makes
	fprintf(stderr, "tbdone no=%zu pass=%zu weak=%zu\n",
		g_block_no, g_pass + 1, nweak);
	g_phase = PH_RECAP;
	if(g_tblock_limit && g_block_no >= g_tblock_limit) g_exit_after_recap = true;
}

// called by FINISH: grade the whole word
static void do_finish(void)
{
	const ToneWord& w = cur_word();
	// every syllable must be answered
	for(int i = 0; i < w.nsyl; ++i)
	{
		if(g_answer[i] == 0)
		{
			set_fb("tone every syllable first", COL_ACCENT, 1500);
			return;
		}
	}
	g_seq++;
	BlockItem& it = g_block[g_block_pos];
	// the FIRST ask of this word in this block freezes its verdict; later
	// asks (after a restart) are tallied but cannot flip known/unknown
	bool first_ask = (it.last_ask < 0);
	it.last_ask = g_seq;

	bool ok = true;
	for(int i = 0; i < w.nsyl; ++i)
	{
		char want = w.tones[i];
		char got = (char)('0' + g_answer[i]);
		g_wrong[i] = (want != got) ? 1 : 0;
		if(want != got) ok = false;
	}
	if(ok)
	{
		it.ncorrect++;
		it.last_good = g_seq;
		g_result_ok = true;
	}
	else
	{
		it.nwrong++;
		g_result_ok = false;
	}
	if(first_ask) it.first_ok = ok;
	g_phase = PH_RESULT;
	g_done_until = SDL_GetTicks() + (ok ? 800 : 2200);
}

// after a result: advance (correct) or restart the block at word 1 (wrong)
static void after_result(void)
{
	if(g_result_ok)
	{
		++g_block_pos;
		next_word();
	}
	else
	{
		// restart this block's pass at question 1 (same words, same tally)
		++g_restarts;
		g_block_pos = 0;
		++g_pass;
		load_word_into_play(g_block[0].wi);
		g_phase = PH_ANSWER;
		set_fb("block restarts at word 1", COL_FAIL, 1800);
	}
}

// ---------------------------------------------------------------------------
// tone answering (shared by real taps and the scripted @TONE/@SYL/@FINISH)
// ---------------------------------------------------------------------------

static void select_syl(int i)
{
	const ToneWord& w = cur_word();
	if(i < 0 || i >= w.nsyl) return;
	g_cur_syl = i;
}

static void set_tone(int n)
{
	const ToneWord& w = cur_word();
	if(n < 1 || n > 5) return;
	if(g_phase != PH_ANSWER) return;
	if(g_cur_syl < 0 || g_cur_syl >= w.nsyl) return;
	g_answer[g_cur_syl] = n;
	// advance to the next unanswered syllable (forward, wrapping); stay put
	// if everything is answered
	for(int step = 1; step <= w.nsyl; ++step)
	{
		int j = (g_cur_syl + step) % w.nsyl;
		if(g_answer[j] == 0) { g_cur_syl = j; return; }
	}
}

// ---------------------------------------------------------------------------
// layout (recomputed every frame)
// ---------------------------------------------------------------------------

static std::vector<SDL_Rect> g_syl_boxes;    // tap areas, one per syllable
static std::vector<SDL_Rect> g_tone_btns;    // 5 tone buttons
static SDL_Rect g_finish_btn;
static int g_hanzi_px = 40;                  // hanzi font size (fit)
static int g_hanzi_cy = 0;                   // hanzi vertical centre
static int g_hint_cy = 0;                    // "tap a tone ..." hint centre

static void compute_layout(void)
{
	const int margin = std::max(16, g_w / 40);

	// bottom control stack: finish button, then the tone row above it
	int fin_h = std::max(84, g_h / 16);
	int tone_h = std::max(96, g_h / 13);
	int gap = std::max(10, g_h / 90);
	int finish_y = g_h - margin - fin_h;
	int tone_y = finish_y - gap - tone_h;
	g_finish_btn.x = margin;
	g_finish_btn.y = finish_y;
	g_finish_btn.w = g_w - 2 * margin;
	g_finish_btn.h = fin_h;

	// five tone buttons across the width
	g_tone_btns.resize(5);
	int tb_w = (g_w - 2 * margin - 4 * gap) / 5;
	for(int i = 0; i < 5; ++i)
	{
		g_tone_btns[i].x = margin + i * (tb_w + gap);
		g_tone_btns[i].y = tone_y;
		g_tone_btns[i].w = tb_w;
		g_tone_btns[i].h = tone_h;
	}

	// hanzi sits in the upper band, the syllable row in the middle band
	int top_zone = std::max(120, g_h / 9);          // progress + warning
	g_hanzi_px = std::min(fit_px(cur_word().chi, g_w * 0.72, std::max(40, g_h / 11)),
		std::max(40, g_h / 11));
	g_hanzi_cy = top_zone + (tone_y - top_zone) * 22 / 100;

	// syllable row: centred a little below the hanzi, tall enough to tap
	int syl_h = std::min(std::max(120, g_h / 13), 250);
	int syl_cy = top_zone + (tone_y - top_zone) * 52 / 100;
	int syl_y = syl_cy - syl_h / 2;

	const ToneWord& w = cur_word();
	int n = w.nsyl > 0 ? w.nsyl : 1;
	int avail = g_w - 2 * margin;
	int sb_gap = std::max(8, g_w / 80);
	int sb_w = (avail - (n - 1) * sb_gap) / n;
	g_syl_boxes.resize(n);
	for(int i = 0; i < n; ++i)
	{
		g_syl_boxes[i].x = margin + i * (sb_w + sb_gap);
		g_syl_boxes[i].y = syl_y;
		g_syl_boxes[i].w = sb_w;
		g_syl_boxes[i].h = syl_h;
	}
	g_hint_cy = tone_y - gap - std::max(14, g_h / 110);
}

// ---------------------------------------------------------------------------
// input
// ---------------------------------------------------------------------------

static bool handle_tap(int x, int y)
{
	if(g_phase == PH_RECAP)
	{
		build_block();
		next_word();
		return true;
	}
	if(g_phase == PH_RESULT)
	{
		after_result();   // any tap continues past the result
		return true;
	}
	// --- PH_ANSWER from here ---
	// tone buttons
	for(int i = 0; i < 5; ++i)
	{
		const SDL_Rect& r = g_tone_btns[i];
		if(x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h)
		{
			set_tone(i + 1);
			return true;
		}
	}
	// finish button
	if(x >= g_finish_btn.x && x <= g_finish_btn.x + g_finish_btn.w
	   && y >= g_finish_btn.y && y <= g_finish_btn.y + g_finish_btn.h)
	{
		do_finish();
		return true;
	}
	// syllable boxes: select that syllable
	for(size_t i = 0; i < g_syl_boxes.size(); ++i)
	{
		const SDL_Rect& r = g_syl_boxes[i];
		if(x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h)
		{
			select_syl((int)i);
			return true;
		}
	}
	return false;
}

static void inject_tap(int x, int y) { handle_tap(x, y); }
static void inject_tone(int n) { set_tone(n); }
static void inject_syl(int i) { select_syl(i); }
static void inject_finish(void)
{
	if(g_phase == PH_ANSWER) do_finish();
	else if(g_phase == PH_RESULT) after_result();
	else if(g_phase == PH_RECAP) { build_block(); next_word(); }
}

// ---------------------------------------------------------------------------
// the state line (driver contract)
// ---------------------------------------------------------------------------

static std::string build_state_line(void)
{
	const char* ph = g_phase == PH_ANSWER ? "answer"
		: g_phase == PH_RESULT ? "result" : "recap";
	const ToneWord& w = cur_word();
	std::string answers;
	for(int i = 0; i < w.nsyl; ++i) answers += (char)('0' + g_answer[i]);

	char buf[2048];
	snprintf(buf, sizeof(buf),
		"WAIT seq=%ld phase=%s frame=%d word=%s syl=%d/%d answers=%s correct=%s "
		"block=%zu pos=%zu/%zu pass=%zu restarts=%zu",
		g_wait_seq, ph, g_dump_counter, w.chi.c_str(),
		g_cur_syl + 1, w.nsyl, answers.c_str(), w.tones.c_str(),
		g_block_no + 1, g_block_pos + 1, g_block.size(), g_pass + 1, g_restarts);
	std::string s(buf);
	if(w.low) s += " warn=1";
	// decide=1 while the current question is the word's FIRST ask in this
	// block, i.e. the ask that freezes the known/unknown verdict
	if(g_phase == PH_ANSWER && g_block_pos < g_block.size()
	   && g_block[g_block_pos].last_ask < 0)
		s += " decide=1";
	if(g_phase == PH_RESULT) s += g_result_ok ? " ok=1" : " ok=0";
	return s;
}

static void write_state_line(void)
{
	if(!g_statefile) return;
	// atomic: the driver reads this file at arbitrary moments
	std::string tmp = std::string(g_statefile) + ".tmp";
	FILE* f = fopen(tmp.c_str(), "w");
	if(!f) return;
	fprintf(f, "%s\n", g_state_last.c_str());
	fclose(f);
	rename(tmp.c_str(), g_statefile);
	++g_wait_seq;
}

// ---------------------------------------------------------------------------
// drawing the scene
// ---------------------------------------------------------------------------

// how a tone is DISPLAYED (buttons + syllable badges): the tone contour as a
// mark instead of a digit - 1 high level, 2 rising, 3 dipping, 4 falling,
// 5 neutral = no tone mark. Internal data and the state line stay digits.
static std::string tone_mark(int n)
{
	switch(n)
	{
	case 1:  return "—";
	case 2:  return "/";
	case 3:  return "v";
	case 4:  return "\\";
	default: return "(no tone)";
	}
}

static void draw_syllable_row(void)
{
	const ToneWord& w = cur_word();
	int n = w.nsyl;
	for(int i = 0; i < n; ++i)
	{
		const SDL_Rect& r = g_syl_boxes[i];
		bool answered = g_answer[i] != 0;
		Uint32 bg = COL_SYLABG;
		Uint32 fg = answered ? COL_TEXT : COL_DIM;
		if(g_phase == PH_RESULT)
		{
			bg = g_wrong[i] ? 0xFF4A2E2Eu : COL_DONE;
			fg = g_wrong[i] ? COL_FAIL : COL_OK;
		}
		else if(answered)
			bg = COL_DONE;
		fill_rect(r.x, r.y, r.w, r.h, bg);
		draw_rect_border(r.x, r.y, r.w, r.h, 2,
			(g_phase == PH_ANSWER && i == g_cur_syl) ? COL_CUR : COL_BTNBRD);

		// the toneless syllable, fitted into the box
		int px = fit_px(w.sylls[i], r.w - 16, std::max(20, r.h / 3));
		draw_text_centered(w.sylls[i], fg, r.x + r.w / 2, r.y + r.h / 2 - (answered ? r.h / 8 : 0), px);

		// the chosen tone as a contour-mark badge under the syllable
		if(answered || g_phase == PH_RESULT)
		{
			int shown = g_phase == PH_RESULT ? (w.tones[i] - '0') : g_answer[i];
			Uint32 bcol = (g_phase == PH_RESULT && g_wrong[i]) ? COL_FAIL
				: (g_phase == PH_RESULT ? COL_OK : COL_ACCENT);
			std::string badge = tone_mark(shown);
			int bpx = fit_px(badge, r.w - 12, std::max(16, r.h / 5));
			draw_text_centered(badge, bcol, r.x + r.w / 2, r.y + r.h * 3 / 4, bpx);
		}
	}
}

static void draw_scene(void)
{
	const ToneWord& w = cur_word();

	// --- top progress line ---
	int prog_px = std::max(20, g_w / 34);
	{
		std::string prog = "Block " + std::to_string(g_block_no + 1)
			+ "  word " + std::to_string(std::min(g_block_pos + 1, g_block.size()))
			+ "/" + std::to_string(g_block.size())
			+ "  pass " + std::to_string(g_pass + 1);
		draw_text_centered(prog, COL_DIM, g_w / 2, prog_px + 14, prog_px);
	}

	// --- "this ask decides" warning: the known/unknown verdict of a word is
	// frozen by its FIRST ask in the block; while the current question is
	// that deciding ask, show a red square + label top-right ---
	if(g_phase == PH_ANSWER && g_block_pos < g_block.size()
	   && g_block[g_block_pos].last_ask < 0)
	{
		int m = std::max(16, g_w / 40);
		int s = std::max(16, g_w / 45);
		int cy = prog_px + 14;              // same line as the progress text
		int sx = g_w - m - s;
		fill_rect(sx, cy - s / 2, s, s, COL_FAIL);
		std::string lab = "this one counts";
		int lpx = std::max(14, g_w / 52);
		double lw = measure_text(lab, lpx);
		draw_text(lab, COL_FAIL, (int)(sx - 10 - lw), cy - lpx / 2, lpx);
	}

	if(g_phase == PH_RECAP)
	{
		// summary screen (100 words do not fit on one screen: show counts);
		// "to review" = words whose FIRST ask in the block was wrong
		size_t nweak = 0;
		for(size_t i = 0; i < g_block.size(); ++i)
			if(!g_block[i].first_ok) ++nweak;
		int big = std::max(28, g_w / 22);
		draw_text_centered("Block " + std::to_string(g_block_no) + " complete",
			COL_TEXT, g_w / 2, g_h / 3, big);
		draw_text_centered(std::to_string(g_block.size() - nweak) + " ok   "
			+ std::to_string(nweak) + " to review",
			COL_DIM, g_w / 2, g_h / 3 + big + 20, std::max(20, g_w / 34));
		draw_text_centered("tap: next block", COL_ACCENT, g_w / 2,
			g_h / 2 + 40, std::max(20, g_w / 34));
		return;
	}

	// --- hanzi (the word being drilled), centred in the upper band ---
	draw_text_centered(w.chi, COL_TEXT, g_w / 2, g_hanzi_cy, g_hanzi_px);

	// --- LOW-confidence reading warning, just under the hanzi ---
	if(w.low)
		draw_text_centered("! this reading may vary", COL_ACCENT, g_w / 2,
			g_hanzi_cy + g_hanzi_px / 2 + std::max(16, g_h / 70),
			std::max(18, g_w / 40));

	// --- syllable row (one toneless-pinyin box per syllable) ---
	draw_syllable_row();

	// --- how-to hint, in the gap above the tone buttons ---
	{
		std::string hint = "tap a tone for the red box, then FINISH";
		int hpx = fit_px(hint, (size_t)(g_w * 0.9), std::max(16, g_w / 46));
		draw_text_centered(hint, COL_DIM, g_w / 2, g_hint_cy, hpx);
	}

	// tone buttons: the contour marks — / v \ and (no tone)
	for(int i = 0; i < 5; ++i)
	{
		const SDL_Rect& r = g_tone_btns[i];
		fill_rect(r.x, r.y, r.w, r.h, COL_BTN);
		bool active = (g_phase == PH_ANSWER && g_answer[g_cur_syl] == i + 1);
		draw_rect_border(r.x, r.y, r.w, r.h, 2, active ? COL_ACCENT : COL_BTNBRD);
		std::string lab = tone_mark(i + 1);
		int bpx = fit_px(lab, r.w - 16, std::max(24, r.h / 2));
		draw_text_centered(lab, active ? COL_ACCENT : COL_TEXT,
			r.x + r.w / 2, r.y + r.h / 2, bpx);
	}

	// finish button
	{
		const SDL_Rect& r = g_finish_btn;
		bool ready = true;
		for(int i = 0; i < w.nsyl; ++i) if(g_answer[i] == 0) ready = false;
		fill_rect(r.x, r.y, r.w, r.h, ready ? 0xFF2E4A2E : COL_BTN);
		draw_rect_border(r.x, r.y, r.w, r.h, 2, ready ? COL_OK : COL_BTNBRD);
		int fpx = std::max(22, r.h / 2);
		draw_text_centered("FINISH", ready ? COL_OK : COL_DIM,
			r.x + r.w / 2, r.y + r.h / 2, fpx);
	}

	// --- result overlay text ---
	if(g_phase == PH_RESULT)
	{
		int rpx = std::max(26, g_w / 24);
		if(g_result_ok)
			draw_text_centered("correct", COL_OK, g_w / 2, g_h / 2 - 20, rpx);
		else
			draw_text_centered("wrong - correct tones shown", COL_FAIL,
				g_w / 2, g_h / 2 - 20, std::max(18, g_w / 40));
	}

	// --- transient feedback line ---
	if(!g_fb.empty() && SDL_GetTicks() < g_fb_until)
		draw_text_centered(g_fb, g_fb_col, g_w / 2, g_finish_btn.y - 30,
			std::max(18, g_w / 42));
}

// ---------------------------------------------------------------------------
// surface + main loop
// ---------------------------------------------------------------------------

static void recreate_surface(int w, int h)
{
	if(g_texture) SDL_DestroyTexture(g_texture);
	delete[] g_pixels;
	g_texture = NULL;
	g_pixels = NULL;
	g_w = w; g_h = h;
	g_texture = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, g_w, g_h);
	g_pixels = new Uint32[(size_t)g_w * g_h];
	std::fill_n(g_pixels, (size_t)g_w * g_h, COL_BG);
	g_full_repaint = true;
}

static void present(void)
{
	if(!g_texture) return;
	g_damage = g_full_repaint ? SDL_Rect{0, 0, g_w, g_h} : g_prev_damage;
	g_full_repaint = false;
	fill_rect(g_damage.x, g_damage.y, g_damage.w, g_damage.h, COL_BG);
	draw_scene();
	if(g_damage.w > 0 && g_damage.h > 0)
	{
		bool ok = (SDL_UpdateTexture(g_texture, &g_damage, g_pixels + (size_t)g_damage.y * g_w, g_w * 4) == 0);
		if(ok) ok = (SDL_RenderCopy(g_renderer, g_texture, &g_damage, &g_damage) == 0);
		if(!ok) g_full_repaint = true;
		SDL_RenderPresent(g_renderer);
	}
	g_prev_damage = g_damage;
}

int main(int argc, char** argv)
{
	(void)argc; (void)argv;
	// Android makes SDL synthesize a MOUSE event for every touch; kill the
	// cross-synthesis so one tap is handled once.
	SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
	SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");

	if(SDL_Init(SDL_INIT_VIDEO) != 0)
	{
		fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
		return 1;
	}

	int w = 0, h = 0;
#ifndef __ANDROID__
	if(getenv("CM_WINDOW")) sscanf(getenv("CM_WINDOW"), "%dx%d", &w, &h);
#endif
	if(w <= 0 || h <= 0)
	{
		SDL_DisplayMode dm;
		if(SDL_GetDesktopDisplayMode(0, &dm) == 0) { w = dm.w; h = dm.h; }
		else { w = 1080; h = 1920; }
	}
	Uint32 flags = 0;
#ifdef __ANDROID__
	flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
#else
	if(getenv("SDL_VIDEODRIVER") && strcmp(getenv("SDL_VIDEODRIVER"), "dummy") == 0)
		flags |= SDL_WINDOW_RESIZABLE;
#endif
	g_window = SDL_CreateWindow("chinese_tones", 0, 0, w, h, flags);
	if(!g_window)
	{
		fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
		return 1;
	}
	g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_SOFTWARE);
	if(!g_renderer) g_renderer = SDL_CreateRenderer(g_window, -1, 0);
	if(!g_renderer)
	{
		fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
		return 1;
	}
	int dw = 0, dh = 0;
	SDL_GL_GetDrawableSize(g_window, &dw, &dh);
	if(dw <= 0 || dh <= 0) SDL_GetWindowSize(g_window, &dw, &dh);
	recreate_surface(dw > 0 ? dw : w, dh > 0 ? dh : h);

	FILE* f = fopen("NotoSansSC.ttf", "rb");
	if(!f) f = fopen("assets/NotoSansSC.ttf", "rb");
	if(f)
	{
		fseek(f, 0, SEEK_END);
		long sz = ftell(f);
		fseek(f, 0, SEEK_SET);
		g_fontdata.resize((size_t)sz);
		size_t got = fread(&g_fontdata[0], 1, (size_t)sz, f);
		fclose(f);
		if((long)got == sz && stbtt_InitFont(&g_font, &g_fontdata[0], stbtt_GetFontOffsetForIndex(&g_fontdata[0], 0)))
			g_font_ok = true;
	}
	if(!g_font_ok)
	{
		fprintf(stderr, "chinese_tones: FATAL: failed to load NotoSansSC.ttf from the working directory\n");
		return 1;
	}

	const char* seed = getenv("CM_SEED");
	if(seed && seed[0]) g_rng.seed((unsigned)atoi(seed));
	else g_rng.seed((unsigned)(time(NULL) ^ (unsigned)SDL_GetTicks()));
	g_statefile = getenv("CM_STATE_FILE");
	g_keysfile = getenv("CM_KEYS_FILE");
	if(g_keysfile) g_scripted = true;
	const char* tblk = getenv("CM_TBLOCK_MAX");
	if(tblk) g_tblock_limit = (size_t)atoi(tblk);

	load_tones("tones_generated.txt");
	load_status(g_statusfile.c_str());
	if(g_words.empty())
	{
		fprintf(stderr, "chinese_tones: FATAL: no usable words in tones_generated.txt\n");
		return 1;
	}
	SDL_Log("chinese_tones: words=%zu window=%dx%d", g_words.size(), g_w, g_h);

	build_block();
	next_word();

	for(;;)
	{
		poll_keys_file();

		SDL_Event ev;
		if(g_scripted)
		{
			while(SDL_PollEvent(&ev))
				if(ev.type == SDL_QUIT) { write_status(); return 0; }
			SDL_Delay(10);
		}
		else
		{
			bool got_ev = (SDL_WaitEventTimeout(&ev, 120) != 0);
			if(got_ev) do
			{
				switch(ev.type)
				{
					case SDL_QUIT:
						write_status();
						return 0;
					case SDL_FINGERDOWN:
						handle_tap((int)(ev.tfinger.x * g_w), (int)(ev.tfinger.y * g_h));
						break;
					case SDL_MOUSEBUTTONDOWN:
						if(ev.button.which == SDL_TOUCH_MOUSEID) break;
						if(ev.button.button == SDL_BUTTON_LEFT)
							handle_tap(ev.button.x, ev.button.y);
						break;
					case SDL_KEYDOWN:
						if(ev.key.keysym.sym == SDLK_ESCAPE || ev.key.keysym.sym == SDLK_AC_BACK)
						{
							write_status();
							return 0;
						}
						break;
					case SDL_WINDOWEVENT:
						if(ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
						   ev.window.event == SDL_WINDOWEVENT_RESIZED)
						{
							int nw = 0, nh = 0;
							SDL_GL_GetDrawableSize(g_window, &nw, &nh);
							if(nw <= 0 || nh <= 0) SDL_GetWindowSize(g_window, &nw, &nh);
							if(nw > 0 && nh > 0 && (nw != g_w || nh != g_h)) recreate_surface(nw, nh);
						}
						break;
					default:
						break;
				}
			} while(SDL_PollEvent(&ev));
		}

		// auto-advance out of the result phase
		if(g_phase == PH_RESULT && SDL_GetTicks() > g_done_until)
			after_result();
		// the recap phase ends the run when the block limit is reached
		if(g_phase == PH_RECAP && g_exit_after_recap)
		{
			// keep the recap frame on disk, then leave
			compute_layout();
			g_state_last = build_state_line();
			present();
			dump_frame();
			write_state_line();
			return 0;
		}

		g_frame_notes.clear();
		g_frame_notes.push_back("word: " + cur_word().chi);
		if(!g_fb.empty()) g_frame_notes.push_back("feedback: " + g_fb);

		compute_layout();
		g_state_last = build_state_line();
		present();
		dump_frame();
		write_state_line();
	}
}