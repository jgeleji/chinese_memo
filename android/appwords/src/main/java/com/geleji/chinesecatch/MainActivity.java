package com.geleji.chinesecatch;

import android.app.Activity;
import android.app.AlertDialog;
import android.os.Bundle;
import android.view.View;
import android.view.ViewGroup;
import android.widget.BaseAdapter;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ListView;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStreamReader;
import java.io.OutputStreamWriter;
import java.io.Writer;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Comparator;
import java.util.Date;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * Word Catch: a quick-capture list for chinese words met in the wild.
 *
 * The point of the app is a word you only KNOW THE SOUND of: you write
 * down whatever you have (a hungarian description, the pinyin you heard,
 * maybe a character, maybe an english guess, a note on the situation) and
 * in the evening the real word is worked out on the computer and added to
 * the study sets (union_q.txt). The app itself never touches those sets.
 *
 * Storage: files/words/words_<yyyy-MM-dd>.txt, one entry per line, fields
 * TAB separated: hungarian, chinese, english, pinyin, description. One
 * file per day; entries keep the file (and date) they were born in, also
 * when edited later. Pulled to the repo with words_pull.sh (run-as works
 * because debug builds are debuggable).
 */
public class MainActivity extends Activity
{
	/** one captured word: five free-text fields + the day it was caught */
	static class Entry
	{
		String date;                 // yyyy-MM-dd, the words_ file it lives in
		String hu, zh, en, py, desc;
	};

	private final List<Entry> entries = new ArrayList<Entry>();
	private File wordsDir;
	private ListView list;

	// in-progress editor: kept so that a configuration change or a process
	// restart while typing does not swallow the word (bug report 2026-12-07:
	// rotating the phone lost what was typed). The manifest already declares
	// configChanges so a plain rotation never recreates the activity; this
	// is the safety net for the cases where it still does.
	private Entry pendingEdit;
	private boolean pendingNew;
	private EditText fHu, fPy, fZh, fEn, fDesc;

	@Override
	protected void onCreate(Bundle savedInstanceState)
	{
		super.onCreate(savedInstanceState);
		android.util.Log.i("WordCatch", "onCreate rc=" + (savedInstanceState != null));
		wordsDir = new File(getFilesDir(), "words");
		if(!wordsDir.exists() && !wordsDir.mkdirs())
			toast("cannot create " + wordsDir);
		load();

		int pad = dp(12);
		LinearLayout root = new LinearLayout(this);
		root.setOrientation(LinearLayout.VERTICAL);

		TextView empty = new TextView(this);
		empty.setText("no words caught yet\n\nuse  +  add word  below\neven if you only know\nhow it sounds");
		empty.setGravity(android.view.Gravity.CENTER);
		empty.setPadding(pad * 2, pad * 4, pad * 2, 0);
		empty.setTextSize(17);

		list = new ListView(this);
		list.setEmptyView(empty);
		list.setDividerHeight(dp(1));
		list.setAdapter(new BaseAdapter()
		{
			public int getCount() { return entries.size(); }
			public Object getItem(int p) { return entries.get(p); }
			public long getItemId(int p) { return p; }
			public View getView(int p, View convertView, ViewGroup parent)
			{
				TextView t = (TextView) convertView;
				if(t == null)
				{
					t = new TextView(MainActivity.this);
					t.setPadding(pad, pad, pad, pad);
					t.setTextSize(16);
				}
				Entry e = entries.get(p);
				t.setText(e.date + "   " + summary(e));
				return t;
			}
		});
		list.setOnItemClickListener((parent, v, pos, id) ->
			editEntry(entries.get(pos), false));

		root.addView(list, new LinearLayout.LayoutParams(
			LinearLayout.LayoutParams.MATCH_PARENT, 0, 1));
		root.addView(empty, new LinearLayout.LayoutParams(
			LinearLayout.LayoutParams.MATCH_PARENT, 0, 1));

		Button add = new Button(this);
		add.setText("+  add word");
		add.setOnClickListener(v -> editEntry(new Entry(), true));
		root.addView(add, new LinearLayout.LayoutParams(
			LinearLayout.LayoutParams.MATCH_PARENT,
			LinearLayout.LayoutParams.WRAP_CONTENT));

		setContentView(root);

		// safety net: an activity that was recreated while the editor was
		// open reopens it with the text that was in flight
		if(savedInstanceState != null && savedInstanceState.containsKey("ed_hu"))
		{
			Entry e = new Entry();
			e.date = savedInstanceState.getString("ed_date");
			e.hu = savedInstanceState.getString("ed_hu");
			e.py = savedInstanceState.getString("ed_py");
			e.zh = savedInstanceState.getString("ed_zh");
			e.en = savedInstanceState.getString("ed_en");
			e.desc = savedInstanceState.getString("ed_desc");
			editEntry(e, savedInstanceState.getBoolean("ed_new"));
		}
	}

	@Override
	protected void onSaveInstanceState(Bundle out)
	{
		super.onSaveInstanceState(out);
		if(pendingEdit != null && fHu != null)
		{
			out.putString("ed_date", pendingEdit.date);
			out.putString("ed_hu", fHu.getText().toString());
			out.putString("ed_py", fPy.getText().toString());
			out.putString("ed_zh", fZh.getText().toString());
			out.putString("ed_en", fEn.getText().toString());
			out.putString("ed_desc", fDesc.getText().toString());
			out.putBoolean("ed_new", pendingNew);
		}
	}

	/** one-line list preview: hungarian [pinyin] chinese english / note */
	private static String summary(Entry e)
	{
		StringBuilder s = new StringBuilder();
		if(!e.hu.isEmpty()) s.append(e.hu);
		if(!e.py.isEmpty()) { if(s.length() > 0) s.append("  "); s.append("[").append(e.py).append("]"); }
		if(!e.zh.isEmpty()) { if(s.length() > 0) s.append("  "); s.append(e.zh); }
		if(!e.en.isEmpty()) { if(s.length() > 0) s.append("  "); s.append(e.en); }
		if(!e.desc.isEmpty()) s.append("\n      ").append(e.desc);
		return s.length() == 0 ? "(empty)" : s.toString();
	}

	// ------------------------------------------------------------------
	// editor: five text boxes, save / delete / cancel
	// ------------------------------------------------------------------
	private void editEntry(final Entry e, final boolean isNew)
	{
		int pad = dp(12);
		LinearLayout box = new LinearLayout(this);
		box.setOrientation(LinearLayout.VERTICAL);
		box.setPadding(pad, pad, pad, 0);

		final EditText hu = field(box, "hungarian - the meaning, or how you would describe it", e.hu);
		final EditText py = field(box, "pinyin - how it sounds (as you heard it)", e.py);
		final EditText zh = field(box, "chinese characters (only if you know them)", e.zh);
		final EditText en = field(box, "english", e.en);
		final EditText desc = field(box, "description - the situation, the person, anything else", e.desc);
		desc.setMinLines(3);
		fHu = hu; fPy = py; fZh = zh; fEn = en; fDesc = desc;
		pendingEdit = e; pendingNew = isNew;

		ScrollView scroll = new ScrollView(this);
		scroll.addView(box, new ViewGroup.LayoutParams(
			ViewGroup.LayoutParams.MATCH_PARENT,
			ViewGroup.LayoutParams.WRAP_CONTENT));

		AlertDialog.Builder b = new AlertDialog.Builder(this)
			.setTitle(isNew ? "new word" : "caught " + e.date)
			.setView(scroll);
		if(!isNew)
			b.setNegativeButton("delete", (d, w) ->
			{
				pendingEdit = null;
				entries.remove(e);
				saveAll();
				refresh();
			});
		b.setNeutralButton("cancel", (d, w) -> pendingEdit = null)
		 .setPositiveButton("save", (d, w) ->
			{
				e.hu = clean(hu.getText().toString());
				e.py = clean(py.getText().toString());
				e.zh = clean(zh.getText().toString());
				e.en = clean(en.getText().toString());
				e.desc = clean(desc.getText().toString());
				if(isNew)
				{
					e.date = today();
					entries.add(0, e);
				}
				pendingEdit = null;
				saveAll();
				refresh();
			});
		b.show();
	}

	private EditText field(LinearLayout box, String hint, String val)
	{
		EditText e = new EditText(this);
		e.setHint(hint);
		e.setText(val);
		e.setTextSize(16);
		box.addView(e, new LinearLayout.LayoutParams(
			LinearLayout.LayoutParams.MATCH_PARENT,
			LinearLayout.LayoutParams.WRAP_CONTENT));
		return e;
	}

	/** tabs and newlines would break the line format: flatten them */
	private static String clean(String s)
	{
		return s.replace('\t', ' ').replace('\r', ' ').replace('\n', ' ')
		    .replaceAll(" +", " ").trim();
	}

	// ------------------------------------------------------------------
	// persistence: one words_<date>.txt per day, tab-separated fields
	// ------------------------------------------------------------------
	private String today()
	{
		return new SimpleDateFormat("yyyy-MM-dd", Locale.US).format(new Date());
	}

	/** entries are kept in DISPLAY order: newest day first, newest entry
	    first inside a day; saveAll() writes each day's file in that order */
	private void load()
	{
		entries.clear();
		File[] files = wordsDir.listFiles();
		if(files == null) return;
		Arrays.sort(files, new Comparator<File>()
		{
			public int compare(File a, File b) { return b.getName().compareTo(a.getName()); }
		});
		for(File f : files)
		{
			String n = f.getName();
			if(!n.startsWith("words_") || !n.endsWith(".txt") || n.length() < 15) continue;
			String date = n.substring(6, n.length() - 4);
			List<String> lines = new ArrayList<String>();
			try
			{
				BufferedReader r = new BufferedReader(new InputStreamReader(
					new FileInputStream(f), StandardCharsets.UTF_8));
				String line;
				while((line = r.readLine()) != null)
					if(!line.isEmpty()) lines.add(line);
				r.close();
			}
			catch(IOException ex) { continue; }
			// newest entry of the day first
			for(int i = lines.size() - 1; i >= 0; --i)
			{
				String[] p = lines.get(i).split("\t", -1);
				Entry e = new Entry();
				e.date = date;
				e.hu = p.length > 0 ? p[0] : "";
				e.zh = p.length > 1 ? p[1] : "";
				e.en = p.length > 2 ? p[2] : "";
				e.py = p.length > 3 ? p[3] : "";
				e.desc = p.length > 4 ? p[4] : "";
				entries.add(e);
			}
		}
	}

	/** rewrite every day's file from the in-memory model; days that lost
	    all their entries lose their file too */
	private void saveAll()
	{
		LinkedHashMap<String, List<Entry>> byDate = new LinkedHashMap<String, List<Entry>>();
		for(Entry e : entries)
		{
			List<Entry> l = byDate.get(e.date);
			if(l == null) { l = new ArrayList<Entry>(); byDate.put(e.date, l); }
			l.add(e);
		}
		File[] files = wordsDir.listFiles();
		if(files != null)
			for(File f : files)
			{
				String n = f.getName();
				if(!n.startsWith("words_") || !n.endsWith(".txt")) continue;
				if(!byDate.containsKey(n.substring(6, n.length() - 4))) f.delete();
			}
		for(Map.Entry<String, List<Entry>> me : byDate.entrySet())
		{
			StringBuilder sb = new StringBuilder();
			for(Entry e : me.getValue())
				sb.append(e.hu).append('\t').append(e.zh).append('\t')
				  .append(e.en).append('\t').append(e.py).append('\t')
				  .append(e.desc).append('\n');
			try { writeFile(new File(wordsDir, "words_" + me.getKey() + ".txt"), sb.toString()); }
			catch(IOException ex) { toast("write failed: " + ex); }
		}
	}

	private static void writeFile(File f, String content) throws IOException
	{
		File tmp = new File(f.getParentFile(), f.getName() + ".tmp");
		Writer w = new OutputStreamWriter(new FileOutputStream(tmp), StandardCharsets.UTF_8);
		w.write(content);
		w.close();
		if(!tmp.renameTo(f))
			throw new IOException("rename failed for " + f);
	}

	private void refresh()
	{
		((BaseAdapter) list.getAdapter()).notifyDataSetChanged();
	}

	private int dp(int v)
	{
		return (int) (v * getResources().getDisplayMetrics().density + 0.5f);
	}

	private void toast(String s)
	{
		Toast.makeText(this, s, Toast.LENGTH_LONG).show();
	}
}