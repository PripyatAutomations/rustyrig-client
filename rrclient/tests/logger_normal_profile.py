#!/usr/bin/env python3
"""Logger Settings and startup use the same Normal profile rules."""
from pathlib import Path
import re

root = Path(__file__).resolve().parents[2]
ui = (root / "rrclient/gtk/gtk.logview.c").read_text()
presets = (root / "rrclient/gtk/gtk.log-profiles.h").read_text()
core = (root / "rrclient/config.layers.c").read_text()
main = (root / "rrclient/main.c").read_text()
defaults = (root / "rrclient/defconfig.c").read_text()
header = (root / "inc/rrclient/log.presets.h").read_text()
config = (root / "config/rrclient.cfg").read_text()

match = re.search(r'#define RRCLIENT_LOG_NORMAL_RULES "([^"]+)"', header)
assert match, "Missing single source of truth for Normal"
normal_expr = match.group(1)
normal = dict(rule.split(":", 1) for rule in normal_expr.split(","))
assert normal == {"*": "warn", "client.health": "info", "cluster.health": "info",
                  "gtk.startup": "info", "map.dataset": "info", "dsp.worker": "info"}

# The profiling recipe intentionally opts back in (it spans C string lines).
assert '"Profiling / performance"' in presets
assert 'profiling.*:debug,profile.*:debug' in presets

def threshold(rules, subsystem):
    matches = []
    for pattern, level in rules.items():
        if (pattern == "*" or subsystem == pattern
                or (pattern.endswith(".*") and
                    (subsystem == pattern[:-2] or subsystem.startswith(pattern[:-1])))):
            matches.append((len(pattern), level))
    return max(matches)[1]

for subsystem in ("profiling.audio", "profiling.gtk", "profile.media.rtp", "profile.bridge", "profile"):
    assert threshold(normal, subsystem) == "warn"
assert threshold(normal, "audio.engine") == "warn"

assert '{"Normal", RRCLIENT_LOG_NORMAL_RULES, ""' in presets
assert 'RRCLIENT_LOG_NORMAL_PROFILE_KEY' in ui
assert 'rrclient_database_setting_get(RRCLIENT_LOG_NORMAL_PROFILE_KEY)' in ui
assert 'const gboolean normal = !g_ascii_strcasecmp(name, "Normal");' in ui
assert '{"log.level", RRCLIENT_LOG_NORMAL_RULES,' in defaults
assert re.search(r'^log\.level=' + re.escape(normal_expr) + r'$', config, re.M)
assert 'rrclient_config_apply_startup_normal_profile();' in main
assert 'rrclient_database_setting_get(RRCLIENT_LOG_NORMAL_PROFILE_KEY)' in core
assert 'dict_add(cfg, "log.level", valid && !migrate_quiet ? saved : RRCLIENT_LOG_NORMAL_RULES);' in core
assert 'RRCLIENT_LOG_PREVIOUS_QUIET_RULES' in core
assert 'g_log_set_default_handler(rrclient_glib_log_handler, GINT_TO_POINTER(1));' in main
assert 'severity == G_LOG_LEVEL_MESSAGE' in main
assert 'Log(LOG_INFO, subsys, "%s", body);' in main
assert main.index('g_log_set_default_handler(rrclient_glib_log_handler, GINT_TO_POINTER(1));') > main.index('logger_init(log_target')
for subsystem in ("gtk.startup", "map.dataset", "dsp.worker"):
    assert threshold(normal, subsystem) == "info"
assert threshold(normal, "glib.message") == "warn"
assert 'ignore_db_config ? NULL :' in core
assert 'file_log_level_value' in core
assert 'RRCLIENT_LOG_PREVIOUS_NORMAL_RULES' in core

# PCM ingress counters are diagnostics; healthy activity must never
# escape Normal as INFO, while loss remains an operational warning.
bridge = (root / "rrclient/local.bridge.c").read_text()
assert 'pcm_fault ? LOG_WARN : LOG_DEBUG' in bridge
assert 'pcm_fault ? "local.bridge.audio" : "profile.bridge"' in bridge
assert '"%s [%s] PCM resampler output:' in bridge
notch = (root / "rrclient/audio.blocks.c").read_text()
assert 'pcm_fault ? "audio.autonotch" : "profile.autonotch"' in notch
assert threshold(normal, "profile.autonotch") == "warn"

# SQL statement traces are opt-in, high volume, and must not flood INFO.
# The config toggles remain under debug.db; the LOG subsystem is db.debug.
database = (root / "rrclient/database.c").read_text()
assert 'cfg_get_bool("debug.db.show-sql", false)' in database
assert 'Log(LOG_DEBUG, "db.debug", "Client SQL: %s", sql);' in database
assert 'Log(LOG_INFO, "debug.db", "Client SQL: %s", sql);' not in database

# No idle server or RTP diagnostics; pending RTP attachments still poll.
assert 'if (!online && !connecting) return;' in main
rtp = (root / "rrclient/media.direct.c").read_text()
poll = rtp[rtp.index("void rrclient_direct_poll(void)"):
           rtp.index("bool rrclient_direct_traffic(")]
assert poll.index("if (!attached)") < poll.index("rr_rtp_socket_poll(")
assert "rr_rtp_socket_close(media_socket);" in poll
assert "last_poll = diag_at = max_gap_us = gaps_over_40ms = gaps_over_100ms = 0;" in poll
assert "if (!c->client || !c->requested || !c->attachment)" in poll
print("PASS: one Normal profile, saved startup override, explicit file/DB recovery")
