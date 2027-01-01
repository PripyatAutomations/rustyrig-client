#!/usr/bin/env python3
"""Source contract for per-view 2D waterfall history scaling (no build)."""
from pathlib import Path

root = Path(__file__).resolve().parents[2]
s = (root / "rrclient/gtk/gtk.spectrum.c").read_text()
assert 'waterfall_history_scale_menu(&p->history_scale,p->history_scale_key' in s
assert s.count('waterfall_history_scale_menu(&p->history_scale,p->history_scale_key') == 2
assert 'waterfall_view_key(gain_key,kind,"2d-history-scale")' in s
assert 'waterfall_pref(*key,0,3)' in s
assert 'return WATERFALL_TIME_ROW_PX*(1u<<MIN(scale,2));' in s
assert 'MIN(count,classic_rows)' in s
assert 'waterfall_2d_pitch(p->history_scale,p->count,available,48)' in s
assert 'waterfall_2d_pitch(p->history_scale,p->count,plot_h,32)' in s
assert 'const unsigned maximum[]={48,160,HISTORY};' in s
assert 'const unsigned maximum[]={32,128,RF_HISTORY};' in s
assert s.count('g_free(p->history_scale_key);') == 2
print("waterfall history scale source contract: PASS")
