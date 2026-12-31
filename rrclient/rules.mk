# The terminal renderer belongs to RustyUI, not RustyAxe. Native
# Windows initially uses GTK and the backend-neutral UI (no POSIX TUI).
RUSTYUI_PKG_CONFIG ?= pkg-config
RRCLIENT_UI_PKGS := $(if $(filter WIN64,$(OS)),librustyui,librustyui-curses librustyui)
ifeq ($(filter clean distclean uninstall gmatrix-clean,$(MAKECMDGOALS)),)
ifneq ($(shell $(RUSTYUI_PKG_CONFIG) --exists $(RRCLIENT_UI_PKGS) && echo yes),yes)
$(error Installed librustyui-curses development headers/library required for rrclient)
endif
endif
CFLAGS_RRCLI += $(shell $(RUSTYUI_PKG_CONFIG) --cflags $(RRCLIENT_UI_PKGS) 2>/dev/null)
# Soundboard GSubprocess/GInputStream live in libgio (core, not GTK).
CFLAGS_RRCLI += $(shell pkg-config --cflags gio-2.0)
LDFLAGS_RRCLI += $(shell pkg-config --libs gio-2.0)
RRCLIENT_UI_LIBS := $(shell $(RUSTYUI_PKG_CONFIG) --libs $(RRCLIENT_UI_PKGS) 2>/dev/null)
# Fail before compiling if the installed backend metadata is broken.
ifeq ($(filter clean distclean uninstall gmatrix-clean,$(MAKECMDGOALS)),)
ifeq ($(filter -lrustyui,$(RRCLIENT_UI_LIBS)),)
$(error Invalid librustyui pkg-config linker flags; reinstall librustyui-dev)
endif
ifneq ($(OS),WIN64)
ifeq ($(filter -lrustyui-curses,$(RRCLIENT_UI_LIBS)),)
$(error Invalid librustyui-curses pkg-config linker flags; reinstall librustyui-curses-dev)
endif
endif
endif

rrclient := $(if $(filter WIN64,$(OS)),bin/rrclient.exe,bin/rrclient)
ifeq ($(OS),WIN64)
# GTK is the sole Windows frontend. These are no-op compatibility symbols
# for older core code that still references the POSIX terminal API.
rrclient_objs += tui.win32.o
endif
rrclient_objs += ws.client.shared.o
rrclient_objs += files.o
rrclient_objs += objects.o
rrclient_objs += objects.events.o
bins += ${rrclient}
# Linux-only polkit/capability helper. Darwin and Windows must not
# compile it: their privilege escalation/time-setting path is separate.
ifeq ($(OS),POSIX)
ifeq ($(shell uname -s),Linux)
# This tool is only launched via pkexec on an explicit WWV Sync system time click.
bins += bin/rr-time-set-helper
bin/rr-time-set-helper: systime-helper/rr-time-set-helper.c
	@mkdir -p bin
	${CC} ${CFLAGS} -std=gnu11 -Wall -Wextra -o $@ $<
endif
endif

rrclient_objs += receiver.directory.o
rrclient_objs += receiver.connect.o
rrclient_objs += hotkeys.o
rrclient_objs += receiver.catalog.o
rrclient_objs += receiver.catalog.openwebrx.o
rrclient_objs += receiver.catalog.spyserver.o
rrclient_objs += receiver.catalog.public.o
rrclient_objs += receiver.failover.o # Priority sequential/random connection candidate planner
rrclient_objs += receiver.favorite-groups.o # Local Favorites folders survive upstream refreshes
ifeq ($(OS),WIN64)
# Use the same full client SDR routing implementation on Windows.
# Only the process/socket-handle inheritance is platform-specific.
rrclient_objs += local.bridge.o local.bridge.win32.spawn.o sdr.local.win32.o
else
rrclient_objs += local.bridge.o sdr.local.o
endif
rrclient_objs += rig.group.o # Server-scoped visual rig labels and script-safe names
rrclient_objs += rrr.uri.o # Safe receive-only desktop protocol dispatcher
rrclient_objs += local.modem.o # RX-only local worker for remote and local SDR PCM
rrclient_objs += spectrum.af.o
rrclient_directory_cflags := $(shell pkg-config --cflags sqlite3)
rrclient_directory_libs := $(shell pkg-config --libs sqlite3)
${BUILD_DIR}/rrclient/receiver.directory.o: extra_cflags += ${rrclient_directory_cflags}

rrclient_objs += audio.o ic.runtime.o soundboard.o vrig.audio.o vrig.mix.o
rrclient_objs += roomvoice.o roomtx.o # Independent room voice and RF TX codec/PCM endpoints
rrclient_objs += recordings.o # Local Ogg/FLAC recording and playback
# Linux recording codecs are an optional module, not a core dependency.
# Windows retains the existing builtin codec path until DLL staging is updated.
USE_RECORDING_CODECS ?= true
# Patchbay native runtime is mandatory for all client frontends (GTK/TUI).
# A missing SDK is a build error, never a silent fallback to old DSP code.
ifeq ($(filter clean distclean uninstall gmatrix-clean debclean,$(MAKECMDGOALS)),)
ifeq ($(shell pkg-config --atleast-version=0.1.1 librustyrig-patchbay && echo yes),)
$(error librustyrig-patchbay development SDK >= 0.1.1 is required; install/build it before rustyrig-client)
endif
endif
CFLAGS_RRCLI += -DRR_HAVE_RRPB=1 $(shell pkg-config --cflags librustyrig-patchbay)
CFLAGS_RRCLI += -DRRPB_MODULE_DIR='"$(shell pkg-config --variable=moduledir librustyrig-patchbay)"'
LDFLAGS_RRCLI += $(shell pkg-config --libs librustyrig-patchbay)
recording_codec_pkgs := flac vorbisenc vorbisfile vorbis ogg
ifneq ($(filter DARWIN WIN64,$(OS)),)
rrclient_objs += recordings.codec.o
recording_codec_core_libs := $(shell pkg-config --libs $(recording_codec_pkgs) 2>/dev/null)
RECORDING_CODECS_BUILD := true
else
rrclient_objs += recordings.codec.loader.o
CFLAGS_RRCLI += $(shell pkg-config --cflags gmodule-2.0)
LDFLAGS_RRCLI += $(shell pkg-config --libs gmodule-2.0)
RECORDING_CODECS_BUILD := $(USE_RECORDING_CODECS)
ifeq ($(USE_RECORDING_CODECS),true)
bins += bin/rrclient-recording-codecs.so
extra_clean += bin/rrclient-recording-codecs.so
bin/rrclient-recording-codecs.so: $(BUILD_DIR)/rrclient/recordings.codec.o
	@mkdir -p bin
	@$(CC) $(LIB_LDFLAGS) -Wl,-Bsymbolic-functions -o $@ $< $(recording_codec_libs) $(GLIB_LIBS) -lm
endif
endif
ifeq ($(RECORDING_CODECS_BUILD),true)
ifeq ($(filter clean distclean uninstall gmatrix-clean,$(MAKECMDGOALS)),)
ifneq ($(shell pkg-config --exists $(recording_codec_pkgs) && echo yes),yes)
$(error Recording codec module requires libflac-dev libogg-dev libvorbis-dev; disable USE_RECORDING_CODECS or install development packages)
endif
endif
endif
recording_codec_cflags := $(shell pkg-config --cflags $(recording_codec_pkgs) 2>/dev/null)
recording_codec_libs := $(shell pkg-config --libs $(recording_codec_pkgs) 2>/dev/null)
$(BUILD_DIR)/rrclient/recordings.codec.o: extra_cflags += $(recording_codec_cflags) $(if $(filter DARWIN WIN64,$(OS)),,-fPIC)
rrclient_objs += audio.blocks.o # Core-owned persistent utility processor instances
rrclient_objs += logic.model.o
# Graph topology, routing documents, control validation and profile restore are linked from librustyrig.
rrclient_objs += tci.listener.o
rrclient_objs += tci.client.o
rrclient_objs += cat.o
rrclient_objs += cat.kpa500.o
rrclient_objs += cat.pty.o		# PTY CAT interface (./dev/ttyCAT0)
rrclient_objs += cat.yaesu.o
rrclient_objs += cfg.network.o          # network config for embedded hosts
rrclient_objs += chat.whois.o
rrclient_objs += cmd.o
rrclient_objs += cmd.admin.o		# Server control tasks
rrclient_objs += cmd.chat.o		# chat commands
rrclient_objs += cmd.completion.o
rrclient_objs += cmd.exec.o
rrclient_objs += cmd.help.o		# help texts
rrclient_objs += cmd.misc.o		# unsorted commands
rrclient_objs += cmd.tabs.o		# tab/window switching
rrclient_objs += api.keys.o # Per-user API credentials, separate from exported settings
rrclient_objs += database.o
rrclient_objs += channel.presets.o # Shared channel library JSON and receiver-independent RX apply
rrclient_objs += space.weather.o # Headless cached NOAA global Kp and X-ray feeds
rrclient_objs += map.store.o # Separate local map/spot databases and Maidenhead positions
rrclient_objs += map.providers.o # Headless overlay provider catalog and source policies
rrclient_objs += map.cache-meta.o # Headless provenance, source and freshness summaries
rrclient_objs += map.pota.o # Age-limited POTA park activation spots
rrclient_objs += map.pskreporter.o # Headless PSK Reporter XML parser, used by GTK map
rrclient_objs += sgp4.o # Native SGP4/SDP4 orbit propagation (MIT, vendored source)
rrclient_objs += map.alerts.o # NWS GeoJSON alert snapshot adapter
rrclient_objs += map.metar.o # Aviation Weather Center observation parser
rrclient_objs += map.wms.o # Validated OGC raster request construction
rrclient_objs += map.quakes.o # Headless USGS earthquake GeoJSON points
rrclient_objs += backup.o
rrclient_objs += config.layers.o
rrclient_objs += identity.store.o
rrclient_objs += connman.o		# connection manager
rrclient_objs += connecting.o	# connection progress snapshots
rrclient_objs += defconfig.o		# default config values
rrclient_objs += events.o		# event handlers
rrclient_objs += thread.dispatch.o
rrclient_objs += frontend.o		# Frontend module host interface
rrclient_objs += m_privmsg.o		# irc privmsg (NYI)
rrclient_objs += main.o			# main loop
rrclient_objs += media.direct.o
rrclient_objs += media.o		# media channel subscribe handling
rrclient_objs += rooms.o		# joined room tracking
rrclient_objs += rrclient.o		# client connection state & core connect/disconnect
rrclient_objs += sercom.o
rrclient_objs += serial.o 
rrclient_objs += supervision.o
rrclient_objs += ui.o			# User interface wrapper (TUI/GTK)
rrclient_objs += ui.bell.o		# Bell/sounds support for the UI
rrclient_objs += ui.statusbar.o
rrclient_objs += ui.serverpicker.o
rrclient_objs += ui.workspace.o
rrclient_objs += ui.layout.o
rrclient_objs += typing.o               # Ephemeral connection-scoped presence
rrclient_objs += userlist.o
rrclient_objs += vfo.o			# VFO management
rrclient_objs += webcam.o		# client-side v4l2 webcam video source
rrclient_objs += win32.o		# support to run in windows
rrclient_objs += wsjtx.o

# XXX: Need moved to librustyirc ASAP
rrclient_objs += cli.irc.o
rrclient_objs += dcc.o
rrclient_objs += irc.o
rrclient_objs += irc.audio.session.o
rrclient_objs += irc.compat.o
rrclient_objs += irc.dcc.o
rrclient_objs += irc.stats.o

#######
# GTK #
#######
# The GTK frontend is built as a dynamically loaded module (bin/rrgtk.so).
# Core rrclient never links GTK; the module carries the GTK dependency.
ifneq (${USE_GTK},false)
USE_GTK := ${USE_GTK}
gtk_module := $(if $(filter WIN64,$(OS)),bin/rrclient-gtk.dll,bin/rrclient-gtk.so)
bins += ${gtk_module}

gtk_module_objs += gtk/cfg.gtkcss.o	# GTK CSS from config file
gtk_module_objs += gtk/gtk.admin.o	# Admin tab
gtk_module_objs += gtk/gtk.admin.controls.o # Node and platform controls
gtk_module_objs += gtk/gtk.admin.access.o   # Access requests and grant review
gtk_module_objs += gtk/gtk.admin.security.o # Mesh trust and revocation
gtk_module_objs += gtk/gtk.admin.cells.o    # Administrative table renderers
gtk_module_objs += gtk/gtk.admin.password.o # Password dialog
gtk_module_objs += gtk/gtk.admin.sessions.o # Session actions
gtk_module_objs += gtk/gtk.admin.privgroup.o # Privilege set editing
gtk_module_objs += gtk/gtk.admin.selection.o # Administrative table selection and filtering
gtk_module_objs += gtk/gtk.alertdialog.o # alert/error/warning dialogs
gtk_module_objs += gtk/gtk.canvas-marks.o # Shared annotation model, selection and rendering
gtk_module_objs += gtk/gtk.audio-routing.o gtk/gtk.patchbay-flows.store.o gtk/gtk.routing-autopan.prefs.o # RX routing, Flow registry and autopan preferences
gtk_module_objs += gtk/gtk.note.o
gtk_module_objs += gtk/gtk.soundboard.o # Colored soundboard pad panels
gtk_module_objs += gtk/gtk.control-graph.o # Boolean gate block view and wiring
gtk_module_objs += gtk/gtk.confirm.o # Reusable privileged-action GTK presentation
gtk_module_objs += gtk/gtk.server-routing.o gtk/gtk.server-gpio.model.o gtk/gtk.server-gpio.paint.o # Server graph, GPIO inventory and painting
gtk_module_objs += gtk/gtk.modem-terminal.o # Keyboard-mode terminal, streaming TX and key-down timer
gtk_module_objs += gtk/gtk.control-panel.o # Draggable in-client control popups
gtk_module_objs += gtk/gtk.chat.o	# Chat related stuff
gtk_module_objs += gtk/gtk.chat-layout.o # Bounded transcript + anchored composer
gtk_module_objs += gtk/gtk.chat-context.o
gtk_module_objs += gtk/gtk.chat-protocol.o
gtk_module_objs += gtk/gtk.chat.highlight.o
gtk_module_objs += gtk/gtk.chat.links.o
gtk_module_objs += gtk/gtk.codecpicker.o # codec picker widget
gtk_module_objs += gtk/gtk.connect-button.o
gtk_module_objs += gtk/gtk.connecting.o # Retro sign-on dialog
gtk_module_objs += gtk/gtk.clock.o # Amber VFD-style local/UTC floating clock
gtk_module_objs += gtk/gtk.profile.o # Optional GTK stall watchdog and callback timing
gtk_module_objs += gtk/gtk.core.o            # Support for a GTK user interface
gtk_module_objs += gtk/gtk.local-browser.o # Reusable local file manager with injectable toolbars
gtk_module_objs += gtk/gtk.scripts.o # Client RustyScript manager
gtk_module_objs += gtk/gtk.script-gui.o # GTK renderer for toolkit-neutral script controls
gtk_module_objs += gtk/gtk.files.o
gtk_module_objs += gtk/gtk.recordings.o # Client recording browser
gtk_module_objs += gtk/gtk.recording-player.o # Waveform player and transport controls
gtk_module_objs += gtk/gtk.remote-config.o # Remote server settings via authenticated admin catalog
gtk_module_objs += gtk/gtk.file-editor.o gtk/gtk.file-editor.config.o gtk/gtk.file-editor.theme.o gtk/gtk.file-editor.backup.o gtk/gtk.file-editor.watched.o gtk/gtk.file-editor.audio.o gtk/gtk.file-editor.syntax.o gtk/gtk.file-editor.completion.o gtk/gtk.file-editor.actions.o # configuration/editor components
gtk_module_objs += gtk/gtk.floating-panel.o
gtk_module_objs += gtk/gtk.scale-container.o # Per-panel native widget zoom wrapper
gtk_module_objs += gtk/gtk.fm-mode.o	# FM mode dialog
gtk_module_objs += gtk/gtk.freqentry.o	# Frequency Entry Widget
gtk_module_objs += gtk/gtk.help.o
gtk_module_objs += gtk/gtk.hotkey.o # Hotkey support
gtk_module_objs += gtk/gtk.identity.o # Local identity and certificate manager
gtk_module_objs += gtk/gtk.irc-format.o # IRC color and Pango markup formatting
gtk_module_objs += gtk/gtk.output.o # Chat/status output and backlog
gtk_module_objs += gtk/gtk.kiwi-panel.o # KiwiSDR floating control panel
gtk_module_objs += gtk/gtk.icons.o
gtk_module_objs += gtk/gtk.logview.o
gtk_module_objs += gtk/gtk.mode-box.o	# Modulation Mode / width box
gtk_module_objs += gtk/gtk.privileges.o
gtk_module_objs += gtk/gtk.receiver-directory.o # Cached public receiver browser
gtk_module_objs += gtk/gtk.directory-sources.o # Editable SDR source list
gtk_module_objs += gtk/gtk.catalog.o # Catalog presentation and inventory state
gtk_module_objs += gtk/gtk.catalog.local.o # Local serial and WSJT-X inventory
gtk_module_objs += gtk/gtk.catalog.health.o # Cluster health and history
gtk_module_objs += gtk/gtk.catalog.view.o # Catalog tree presentation and filtering
gtk_module_objs += gtk/gtk.catalog.controls.o # Property and rig menu controls
gtk_module_objs += gtk/gtk.catalog.inventory.o # Inventory snapshots and domain union
gtk_module_objs += gtk/gtk.screensaver.o # Idle screensaver and gmatrix launcher
gtk_module_objs += gtk/gtk.serial.o
gtk_module_objs += gtk/gtk.spectrum.o
gtk_module_objs += gtk/gtk.supervision.o # Independent supervision dialogs
# Build the notification provider only when requested. Its API declarations
# and every call site use the same RR_GTK_HAS_LIBNOTIFY feature guard.
ifeq (${USE_LIBNOTIFY},true)
ifeq ($(shell pkg-config --exists libnotify && echo yes),)
$(error USE_LIBNOTIFY=true but libnotify development files are unavailable (pkg-config libnotify))
endif
gtk_module_objs += gtk/gtk.notify.o
notify_cflags := $(shell pkg-config --cflags libnotify)
notify_ldflags := $(shell pkg-config --libs libnotify)
endif
gtk_module_objs += gtk/gtk.ptt-btn.o	# Push To Talk (PTT) button in GUI
gtk_module_objs += gtk/gtk.serveredit.o	# Serve editor
gtk_module_objs += gtk/gtk.serverpick.o	# server picker window
gtk_module_objs += gtk/gtk.syslog.o	# syslog tab
gtk_module_objs += gtk/gtk.tabs.menu.o
gtk_module_objs += gtk/gtk.tabs.o
gtk_module_objs += gtk/gtk.decoders.o gtk/gtk.decoder-archive.o # decoder view and separated decode archive
gtk_module_objs += gtk/gtk.channel-presets.o # Cross-receiver channel memory manager
gtk_module_objs += gtk/gtk.map.o # Offline dual-scale Natural Earth and decode spot map
gtk_module_objs += gtk/gtk.satellite-alert.o # Actionable satellite AOS dialog (Tune/Dismiss)
gtk_module_objs += gtk/gtk.spots-history.o # Persistent callsign notes, CQ and QSO history
gtk_module_objs += gtk/gtk.terminal.o
gtk_module_objs += gtk/gtk.txpower.o	# TX power box
gtk_module_objs += gtk/gtk.userlist.o	# GTK part of the userlist
gtk_module_objs += gtk/gtk.vfo-box.o	# VFO box element
gtk_module_objs += gtk/gtk.vol-box.o	# Volume widget
gtk_module_objs += gtk/gtk.winmgr.o	# window management
gtk_module_objs += gtk/gtk.window.o # Main window layout, fullscreen and dialogs
ifeq ($(OS),WIN64)
gtk_module_objs += gtk/gtk.win32.o # Native DWM theme integration stays inside GTK DLL
endif
gtk_module_objs += gtk/gtk.webcam.o	# webcam/video viewer window
gtk_module_objs += gtk/gtk.zoom.o       # Whole-interface GTK zoom
gtk_module_objs += gtk/module.o	        # Module entry points
gtk_module_objs += gtk/ui.speech.o	# Support for screener readers
endif

###########################################


# Application-owned handlers moved out of standalone librrprotocol.
rrclient_objs += cli.alert.o
rrclient_objs += cli.chat.o
rrclient_objs += cli.error.o
rrclient_objs += cli.main.o
rrclient_objs += cli.media.o
rrclient_objs += cli.notice.o
rrclient_objs += cli.ping.o
rrclient_objs += cli.rigctl.o
rrclient_objs += cli.syslog.o

# Protocol-facing application components, not shared library code.
rrclient_objs += cfg.servers.o
rrclient_objs += ws.auth.o
rrclient_objs += ws.serial.o

# RustyScript provides the shared control graph and scripting host.
# A maintenance target must not need installed SDKs merely to remove
# generated objects. Retain the full object list for extra_clean, but
# enforce the SDK and link checks on actual builds.
ifneq ($(filter clean distclean uninstall gmatrix-clean,$(MAKECMDGOALS)),)
RRCLIENT_SCRIPT_SDK_READY := yes
else
RRCLIENT_SCRIPT_SDK_READY := $(shell pkg-config --exists librustyscript && echo yes)
endif
ifeq ($(RRCLIENT_SCRIPT_SDK_READY),yes)
rrclient_objs += script.o script.api.o script.sdr.o script.settings.o script.graph.o script.rackbay.o
# RustyScript host and common bindings are supplied by librustyrig.
CFLAGS_RRCLI += -DRR_HAVE_RUSTYSCRIPT $(shell pkg-config --cflags librustyscript 2>/dev/null)
RRCLIENT_SCRIPT_LIBS := $(shell pkg-config --libs librustyscript 2>/dev/null)
# Check the actual linked runtime, not just the existence of librustyscript.pc.
# A stale .so can satisfy pkg-config but lack the required VM symbols.
.PHONY: rrclient-rustyscript-link-check
rrclient-rustyscript-link-check:
	@mkdir -p $(BUILD_DIR)
	@printf '%s\n' '#include <librustyscript/control.graph.h>' 'extern void *rrs_vm_new(void); int main(void) { rr_control_graph_t *g=rr_control_graph_new(); rr_control_graph_set_gate_processor(g,0,0); rr_control_graph_free(g); return !rrs_vm_new(); }' | \
	   $(CC) $(CFLAGS) $(shell pkg-config --cflags librustyscript) -x c - -x none $(RRCLIENT_SCRIPT_LIBS) $(LDFLAGS) -o $(BUILD_DIR)/rustyscript-link-check$(if $(filter WIN64,$(OS)),.exe,) || { \
	   echo 'ERROR: librustyscript runtime link failed; reinstall rebuilt librustyscript1 and librustyscript-dev'; \
	   echo 'pkg-config libs:'; pkg-config --libs librustyscript; exit 1; }
	@rm -f $(BUILD_DIR)/rustyscript-link-check$(if $(filter WIN64,$(OS)),.exe,)
${rrclient}: | rrclient-rustyscript-link-check
else
$(error Installed librustyscript development package required for shared control graph)
endif

rrclient_real_objs := $(foreach x, ${rrclient_objs}, ${BUILD_DIR}/rrclient/${x})
extra_clean += ${rrclient_real_objs}

gtk_module_real_objs := $(foreach x, ${gtk_module_objs}, ${BUILD_DIR}/rrclient/${x})
extra_clean += ${gtk_module_real_objs} ${gtk_module}

# GTK module objects need GTK cflags: compile with USE_GTK defined only for
# these files.
vte_gtk3_available := $(shell pkg-config --exists vte-2.91 && echo true)
ifeq ($(vte_gtk3_available),true)
VTE_CFLAGS := $(shell pkg-config --cflags vte-2.91) -DRR_HAVE_VTE=1
VTE_LIBS := $(shell pkg-config --libs vte-2.91)
endif
GTK_CFLAGS := ${GTK_MODULE_CFLAGS} ${VTE_CFLAGS}
ifeq (${USE_LIBNOTIFY},true)
GTK_CFLAGS += -DRR_GTK_HAS_LIBNOTIFY=1 ${notify_cflags}
endif
# Embed the canonical .version at compile time, not a separately maintained UI string.
GTK_CFLAGS += -DRR_CLIENT_VERSION='"$(VERSION)"'


# The entire graph and schematic renderer is supplied by librustyui-gtk.
# Record a real DT_NEEDED dependency so dlopen never relies on accidentally
# finding rrui_gtk_schematic_draw() in the client process.
GTK_RENDERER_LIBS := $(shell $(RUSTYUI_PKG_CONFIG) --libs librustyui-gtk 2>/dev/null)
ifneq ($(USE_GTK),false)
ifeq ($(filter clean distclean uninstall gmatrix-clean,$(MAKECMDGOALS)),)
ifneq ($(shell $(RUSTYUI_PKG_CONFIG) --exists librustyui-gtk && echo yes),yes)
$(error GTK frontend requires librustyui-gtk-dev (pkg-config librustyui-gtk))
endif
ifeq ($(filter -lrustyui-gtk,$(GTK_RENDERER_LIBS)),)
$(error Invalid librustyui-gtk link flags; reinstall librustyui-gtk-dev)
endif
endif
endif
GTK_LDFLAGS := $(shell pkg-config --libs gtk+-3.0 sqlite3) ${VTE_LIBS} $(RRCLIENT_UI_LIBS) $(GTK_RENDERER_LIBS) -lm
# Optional GTK3 OpenGL acceleration. USE_OPENGL=false is a hard
# compile-time opt-out, even on hosts with libepoxy installed.
# The default is enabled; absent libepoxy, Cairo remains available.
USE_OPENGL ?= true
ifneq ($(OS),WIN64)
ifneq ($(USE_OPENGL),false)
ifeq ($(shell pkg-config --exists epoxy 2>/dev/null && echo yes),yes)
GTK_CFLAGS += $(shell pkg-config --cflags epoxy) -DRR_WATERFALL_GPU_GL=1
GTK_LDFLAGS += $(shell pkg-config --libs epoxy)
else
$(warning OpenGL enabled but libepoxy development files unavailable; using Cairo waterfall renderer)
endif
endif
endif
ifeq (${USE_LIBNOTIFY},true)
GTK_LDFLAGS += ${notify_ldflags}
endif
ifeq ($(OS),WIN64)
# Unlike ELF dlopen(), PE/COFF requires the GTK DLL to resolve all direct
# references at link time. Import executable-owned functions from rrclient.exe.a
# and link shared libraries directly for the APIs GTK calls. Keep this
# Windows-only: Linux deliberately resolves host symbols at dlopen time.
GTK_LDFLAGS += $(RRCLIENT_SCRIPT_LIBS) -lrustyrig -lfwdspmgr -lrrprotocol -lrustyaxe -lrustyirc -lcrypto -larchive
GTK_LDFLAGS += -ldwmapi -ladvapi32 -lgdi32
LDFLAGS_RRCLI += -ladvapi32
endif

# GNU make does not detect compiler/linker option changes on its own.
# Keep separate signatures so editing GTK link dependencies or adding a
# GTK translation unit does not throw away already-compiled objects.
# Make's `$(file)` writes flags verbatim: quoted -D definitions must never
# be interpolated into shell source.
GTK_COMPILE_SIGNATURE_INPUT := $(BUILD_DIR)/rrclient/gtk-compile.signature.input
GTK_LINK_SIGNATURE_INPUT := $(BUILD_DIR)/rrclient/gtk-link.signature.input
$(shell mkdir -p $(dir $(GTK_COMPILE_SIGNATURE_INPUT)))
$(file >$(GTK_COMPILE_SIGNATURE_INPUT),$(CC) $(CFLAGS_RRCLI) $(CFLAGS) $(CFLAGS_WARN) $(GTK_CFLAGS) $(notify_cflags) $(USE_LIBNOTIFY))
$(file >$(GTK_LINK_SIGNATURE_INPUT),$(CC) $(LIB_LDFLAGS) $(LDFLAGS) $(GTK_LDFLAGS) $(notify_ldflags) $(GTK_HOST_IMPORT) $(gtk_module_objs) $(GTK_RENDERER_LIBS))
GTK_COMPILE_SIGNATURE := $(shell sha256sum $(GTK_COMPILE_SIGNATURE_INPUT) | cut -c1-32)
GTK_LINK_SIGNATURE := $(shell sha256sum $(GTK_LINK_SIGNATURE_INPUT) | cut -c1-32)
GTK_COMPILE_SIGNATURE_FILE := $(BUILD_DIR)/rrclient/gtk-compile.signature
GTK_LINK_SIGNATURE_FILE := $(BUILD_DIR)/rrclient/gtk-link.signature
ifneq ($(shell cat $(GTK_COMPILE_SIGNATURE_FILE) 2>/dev/null),$(GTK_COMPILE_SIGNATURE))
$(shell printf '%s\n' '$(GTK_COMPILE_SIGNATURE)' > $(GTK_COMPILE_SIGNATURE_FILE).tmp && mv -f $(GTK_COMPILE_SIGNATURE_FILE).tmp $(GTK_COMPILE_SIGNATURE_FILE); rm -f $(gtk_module_real_objs) $(gtk_module))
endif
ifneq ($(shell cat $(GTK_LINK_SIGNATURE_FILE) 2>/dev/null),$(GTK_LINK_SIGNATURE))
$(shell printf '%s\n' '$(GTK_LINK_SIGNATURE)' > $(GTK_LINK_SIGNATURE_FILE).tmp && mv -f $(GTK_LINK_SIGNATURE_FILE).tmp $(GTK_LINK_SIGNATURE_FILE); rm -f $(gtk_module))
endif

# Generate a catalog of literal log subsystems for the GTK level composer.
RR_LOG_SUBSYSTEM_SOURCES := $(shell find rrclient -type f \( -name '*.c' -o -name '*.h' \) 2>/dev/null)
RR_LOG_SUBSYSTEM_HEADER := ${BUILD_DIR}/rrclient/log-subsystems.h
${RR_LOG_SUBSYSTEM_HEADER}: tools/releng-log-subsystems.pl ${RR_LOG_SUBSYSTEM_SOURCES}
	@mkdir -p $(dir $@)
	@perl tools/releng-log-subsystems.pl > $@.tmp || { rm -f $@.tmp; exit 1; }
	@if test -r $@ && cmp -s $@.tmp $@; then touch $@; rm -f $@.tmp; else mv $@.tmp $@; fi

${BUILD_DIR}/rrclient/gtk/gtk.logview.o: ${RR_LOG_SUBSYSTEM_HEADER}
${BUILD_DIR}/rrclient/gtk/gtk.logview.o: extra_cflags += -I${BUILD_DIR}/rrclient

${BUILD_DIR}/rrclient/gtk/%.o: rrclient/gtk/%.c ${BUILD_HEADERS} GNUmakefile rrclient/rules.mk ${BUILD_DIR}/build_config.h ${OBJECT_ORDER_ONLY}
	@${RM} -f $@
	@mkdir -p $(shell dirname $@)
	@echo "[compile-gtk] $< => $@"
	@${CC} ${CFLAGS_RRCLI} ${CFLAGS} ${CFLAGS_WARN} ${extra_cflags} ${GTK_CFLAGS} -MMD -MP -MF $(@:.o=.d) -MT $@ -o $@ -c $< || exit 2

${BUILD_DIR}/rrclient/gtk/cfg.gtkcss.o: rrclient/gtk/cfg.gtkcss.c ${BUILD_HEADERS} GNUmakefile rrclient/rules.mk ${BUILD_DIR}/build_config.h ${OBJECT_ORDER_ONLY}
	@${RM} -f $@
	@mkdir -p $(shell dirname $@)
	@echo "[compile-gtk] $< => $@"
	@${CC} ${CFLAGS_RRCLI} ${CFLAGS} ${CFLAGS_WARN} ${extra_cflags} ${GTK_CFLAGS} -MMD -MP -MF $(@:.o=.d) -MT $@ -o $@ -c $< || exit 2

${BUILD_DIR}/rrclient/gtk/module.o: rrclient/gtk/module.c ${BUILD_HEADERS} GNUmakefile rrclient/rules.mk ${BUILD_DIR}/build_config.h ${OBJECT_ORDER_ONLY}
	@${RM} -f $@
	@mkdir -p $(shell dirname $@)
	@echo "[compile-gtk] $< => $@"
	@${CC} ${CFLAGS_RRCLI} ${CFLAGS} ${CFLAGS_WARN} ${extra_cflags} ${GTK_CFLAGS} -MMD -MP -MF $(@:.o=.d) -MT $@ -o $@ -c $< || exit 2

${BUILD_DIR}/rrclient/gtk/ui.speech.o: rrclient/gtk/ui.speech.c ${BUILD_HEADERS} GNUmakefile rrclient/rules.mk ${BUILD_DIR}/build_config.h ${OBJECT_ORDER_ONLY}
	@${RM} -f $@
	@mkdir -p $(shell dirname $@)
	@echo "[compile-gtk] $< => $@"
	@${CC} ${CFLAGS_RRCLI} ${CFLAGS} ${CFLAGS_WARN} ${extra_cflags} ${GTK_CFLAGS} -MMD -MP -MF $(@:.o=.d) -MT $@ -o $@ -c $< || exit 2

# The GTK frontend module. It resolves the frontend host API (and all core
# client API it uses) from the rrclient executable itself, which is linked
# with -rdynamic so the module's undefined symbols bind against the host at
# dlopen() time. Link the separate RustyUI GTK renderer explicitly.
# Windows DLLs need the client executable's generated PE import library.
GTK_HOST_IMPORT := $(if $(filter WIN64,$(OS)),-L$(BUILD_DIR) -l:rrclient.exe.a,)
${gtk_module}: ${BUILD_HEADERS} ${gtk_module_real_objs} $(if $(filter WIN64,$(OS)),${rrclient})
	@echo "[link] $@ from $(words ${gtk_module_real_objs}) objects"
	@${CC} ${LIB_LDFLAGS} -o $@ ${gtk_module_real_objs} ${LDFLAGS} ${GTK_LDFLAGS} ${notify_ldflags} $(GTK_HOST_IMPORT) || exit 2
ifeq ($(OS),WIN64)
	@objdump -f $@ | grep -Fq pei-x86-64 || { echo "ERROR: GTK module is not Win64 PE" >&2; exit 2; }
else
	@readelf -d $@ | grep -Fq librustyui-gtk.so.1 || { echo 'ERROR: rrclient-gtk.so does not depend on librustyui-gtk.so.1' >&2; exit 2; }
	@nm -D --undefined-only $@ | grep -Fq rrui_gtk_schematic_draw || { echo 'ERROR: schematic renderer reference missing from GTK module' >&2; exit 2; }
	@if nm -D --undefined-only $@ | grep -Fq ui_notify_message; then echo 'ERROR: rrclient-gtk.so has an unresolved ui_notify_message reference; check USE_LIBNOTIFY and rebuild GTK module objects' >&2; exit 2; fi
	@if nm -D --defined-only $@ | grep -E ' [TW] (rr_gtk_graph_draw|rr_gtk_graph_hit|rrui_gtk_schematic_draw)$$' >/dev/null; then echo 'ERROR: GTK module embeds a duplicate graph renderer' >&2; exit 2; fi
endif
	@ls -a1ls $@
	@file $@


${BUILD_DIR}/rrclient/%.o: rrclient/%.c ${BUILD_HEADERS} GNUmakefile rrclient/rules.mk ${BUILD_DIR}/build_config.h ${OBJECT_ORDER_ONLY}
	@${RM} -f $@
	@mkdir -p $(shell dirname $@)
	@echo "[compile] $< => $@"
	@${CC} ${CFLAGS_RRCLI} ${CFLAGS} ${CFLAGS_WARN} ${extra_cflags} -MMD -MP -MF $(@:.o=.d) -MT $@ -o $@ -c $< || exit 2

ifneq ($(filter DARWIN WIN64,$(OS)),)
RRCLIENT_AS_NEEDED_OFF :=
RRCLIENT_AS_NEEDED_ON :=
else
RRCLIENT_AS_NEEDED_OFF := -Wl,--no-as-needed
RRCLIENT_AS_NEEDED_ON := -Wl,--as-needed
endif

# Keep the linker comma outside GNU Make function argument parsing.
ifeq ($(OS),WIN64)
WIN64_HOST_EXPORT_FLAGS := -Wl,--export-all-symbols -mwindows
endif

${rrclient}: ${BUILD_HEADERS} ${libmongoose} ${rrclient_real_objs}
	@echo "[link] $@ from $(words ${rrclient_real_objs}) objects"
	@${CC} $(CLIENT_EXPORT_FLAGS) $(WIN64_HOST_EXPORT_FLAGS) -o $@ ${rrclient_real_objs} ${LDFLAGS_RRCLI} ${rrclient_directory_libs} $(recording_codec_core_libs) $(RRCLIENT_SCRIPT_LIBS) $(RRCLIENT_UI_LIBS) -lrustyaxe -lrrprotocol -lrustyirc -lcrypto -larchive $(RRCLIENT_AS_NEEDED_OFF) -lfwdspmgr $(RRCLIENT_AS_NEEDED_ON) -lm ${LDFLAGS} $(if $(filter true,$(USE_MONGOOSE)),-lmongoose,) || exit 2
ifeq ($(filter DARWIN WIN64,$(OS)),)
ifneq ($(USE_GTK),false)
	@nm -D --defined-only $@ | grep -Fwq rr_map_psk_free || { echo 'ERROR: rrclient does not export rr_map_psk_free required by GTK map' >&2; exit 2; }
endif
endif
	@ls -a1ls $@
	@file $@
	@size $@

# Shared hotkey registry smoke test: mock persistent settings, no GTK/TUI.
.PHONY: test-client-hotkeys
test-client-hotkeys:
	@mkdir -p $(BUILD_DIR)/rrclient
	@$(CC) $(CFLAGS) -Iinc -o $(BUILD_DIR)/rrclient/test-hotkeys rrclient/tests/hotkeys.c rrclient/hotkeys.c $(GLIB_LIBS) $(AXE_SYSTEM_LDFLAGS) -lrustyaxe
	@$(BUILD_DIR)/rrclient/test-hotkeys

# Dependency files are emitted by the C compiler as a side effect of
# building objects. Never let Make's built-in %: %.o rule try to link
# a missing .d file, especially while cleaning an old build tree.
RRCLIENT_DEPFILES := $(rrclient_real_objs:.o=.d) $(gtk_module_real_objs:.o=.d)
$(RRCLIENT_DEPFILES): ;
ifneq ($(strip $(if $(MAKECMDGOALS),$(filter-out clean distclean debclean uninstall gmatrix-clean,$(MAKECMDGOALS)),all)),)
-include $(RRCLIENT_DEPFILES)
endif
extra_clean += $(RRCLIENT_DEPFILES)
