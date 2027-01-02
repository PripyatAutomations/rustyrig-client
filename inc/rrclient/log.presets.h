/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RRCLIENT_LOG_PRESETS_H
#define RRCLIENT_LOG_PRESETS_H

/* Single source of truth for Logger Settings > Normal and the initial
 * client filter, including headless/TUI startup. Profiling diagnostics
 * remain available with the separate explicit profiling recipe. */
/* Keep routine diagnostics quiet except for health and low-volume startup/lifecycle messages. */
#define RRCLIENT_LOG_NORMAL_RULES "*:warn,client.health:info,cluster.health:info,gtk.startup:info,map.dataset:info,dsp.worker:info"
#define RRCLIENT_LOG_PREVIOUS_QUIET_RULES "*:warn,client.health:info,cluster.health:info"
#define RRCLIENT_LOG_PREVIOUS_NORMAL_RULES "*:info,profiling.*:warn,profile.*:warn"
#define RRCLIENT_LOG_NORMAL_PROFILE_KEY "ui.gtk.log.profile.Normal"

#endif
