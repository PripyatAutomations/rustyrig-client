# GStreamer in compound routing pages

GStreamer is owned exclusively by fwdsp on Linux, Windows and macOS.
Neither rrclient, its GTK module, rrserver, nor the shared routing library
links or dynamically loads the GStreamer runtime.

The retired standalone Pipelines/Srv Pipelines tabs are replaced by the
shared Local and Remote graph editors and Complex Block workbench.
The Add palette and Explorer obtain factory, provider, version and pad
metadata from a one-shot fwdsp subprocess on the processing host.

```sh
fwdsp --catalog-json
printf '%s' 'fakesrc name=src ! fakesink name=sink' | fwdsp --parse-pipeline-json
```

Both commands emit schema-versioned JSON on stdout and diagnostics on
stderr. The parser accepts at most 8192 bytes of launch text on stdin and
reports element identities, concrete connected pads, and supported LV2
property metadata. It does not set a pipeline to PLAYING or attach it to
a live audio graph. The shared host API uses the configured worker path,
a bounded timeout and cached catalog metadata; it never falls back to
in-process GStreamer inspection.

Use **Codec Defaults** to create inert drafts of the built-in RX/TX
recipes. **Import Saved Codecs…** reads existing `[pipelines]` entries
on the local host and reconstructs the actual parsed topology with
concrete pad names. Original launch text remains attached to the draft.
Missing factories or unresolved dynamic pads are not invented. Remote
defaults remain source-only until the selected server supports pipeline
inspection RPC; a remote import must not consult the local plugin registry.

The compound graph editor's preview/export does not hot-swap the active
worker or authorize audio routing or PTT. Static config-file pipelines
remain supported, including on headless servers.

## Endpoint clocks and generated pipeline plans

The client now supplies sound-card endpoint sample rates explicitly via
`fwdsp_audio_capture_start_rate()` or `fwdsp_audio_playback_start_rate()`.
The manager passes `-R 44100` or `-R 48000` to the fwdsp child. The child
sets the named `processor-device-caps` capsfilter and stereo playback appsrc
caps *at runtime*, rather than rewriting the configured launch description.
The 16 kHz radio codec and modem contracts remain unchanged.

The upcoming editor-generated pipeline feature should build from a typed
model (elements, pads, links, sample formats, channel layouts, clock domains
and transport endpoints), validate it, then serialize a launch definition or
worker topology transaction. Keep *requested* endpoint rate and *negotiated*
device caps distinct; runtime fwdsp inspection should eventually publish
the measured caps. No automatic GStreamer graph generator or hot-edit
transaction has been implemented yet.

