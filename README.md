
> [!CAUTION]
> THIS SHIT IS SO VIBECODED, USE AT YOUR OWN RISK!!!! but i tested, for vibecode its very stable

# PNM — PipeWire Node Mixer

A lightweight, native Linux node-based audio mixer for **PipeWire** and **WirePlumber**, built with Qt 6 (Widgets) in C++20.

The whole application is a visual audio graph: every physical device, application stream,
virtual device and audio processor is a real PipeWire node, and every cable you draw is a
real PipeWire link.

![overview](data/screenshot.png)

## Features

- **Live PipeWire graph** — discovers audio nodes, ports and links straight from PipeWire's
  registry (`libpipewire`). Changes to the system appear immediately; the canvas is not a
  simulation.
- **Node editor** — infinite canvas with zoom/pan, drag-to-connect ports, multi-input /
  branching / parallel routing, link selection, node bypass, duplication, deletion,
  context menu, auto-arrange and fit-view.
- **Inline node controls** — key parameters of every processor (all 10 EQ bands, compressor
  threshold/ratio/makeup, delay time/feedback/mix, …) are drawn directly on the node card
  and can be dragged right on the canvas. Double-click a control to reset it, double-click
  a node header to rename the node.
- **Touchpad-friendly navigation** — two-finger scroll pans the canvas, pinch zooms
  (native gesture), Ctrl+scroll zooms, mouse wheel still zooms around the cursor.
- **Audio processors** (each is its own real-time PipeWire filter node):
  - Equalizer (10-band graphic + preamp, with live response curve)
  - Compressor, Limiter, Noise Gate, Noise Suppression (spectral gate)
  - Bass Boost, Gain, Volume, Stereo Balance, Channel Mixer
  - Reverb, Delay
- **Virtual devices** — create virtual microphones (`Audio/Source/Virtual`) and virtual
  speakers (`Audio/Sink/Virtual`) natively via PipeWire's `support.null-audio-sink` adapter
  factory. They are real, clocked devices selectable in Discord, OBS, browsers, etc.
- **Real-time visualization** — input/output meters, peak hold, clipping indicators,
  per-node frequency spectrum, EQ response curve and animated cable activity.
- **Undo / redo** — snapshot-based, covering node creation/deletion/moves, parameter
  changes, routing changes, presets and graph loads.
- **Persistence & presets** — named graphs are saved as JSON; the current session is
  restored automatically on startup. Built-in presets:
  - Clean microphone
  - Broadcast microphone
  - Bass-enhanced headphones
  - Desktop audio processing
  - App audio to virtual microphone
- **Themes** — dark "Ember & Emerald" and light "Paper & Pine" palettes with a green accent
  (warm node colors: amber processors, coral outputs, orchid virtual devices). Uses the
  system icon theme for the toolbar and the system font. The choice is remembered.
- **Resilience** — validates connections (no self-loops / feedback cycles), keeps routing
  when nodes temporarily disappear, and reconnects to PipeWire automatically.

## Build

Requirements (Fedora names):

```bash
sudo dnf install gcc-c++ cmake qt6-qtbase-devel pipewire-devel
```

Build & run:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/pnm
```

Optional install:

```bash
sudo cmake --install build
```

## Tests

An offline DSP self-test exercises every processor (gain staging, EQ, compression, limiter,
gate, spectral noise suppression, reverb, delay and parameter extremes):

```bash
./build/dsp-selftest
```

## Architecture

```
src/
  core/
    Engine.{h,cpp}         – single native PipeWire client (thread loop, context, core,
                             registry); creates/destroys filter nodes and virtual devices;
                             creates/destroys links; snapshots graph state for the UI
    Processor.h            – real-time processor interface + parameter descriptors
    ProcessorFactory.h     – processor registry
  dsp/
    Biquad.h               – RBJ biquad filters / magnitude response
    Fft.h                  – allocation-free radix-2 FFT
    Processors.cpp         – all built-in DSP processors
  model/
    GraphSession.{h,cpp}   – graph model (nodes, desired edges, positions); reconciles
                             the model with the live PipeWire graph; undo/redo; JSON
                             persistence; preset instantiation
    Presets.{h,cpp}        – built-in preset definitions
  ui/
    NodeCanvas.{h,cpp}     – custom-painted node editor (selection, cables, pan/zoom)
    Sidebar.{h,cpp}        – devices, applications, virtual devices, saved graphs, presets
    Inspector.{h,cpp}      – node properties, sliders, meters, spectrum, EQ curve
    Widgets.{h,cpp}        – level meter, spectrum view, EQ curve, status pill
    Theme.{h,cpp}          – dark/light themes and application style sheet
    MainWindow.{h,cpp}     – toolbar, layout, dialogs, shortcuts, autosave
  main.cpp
tests/
  dsp_selftest.cpp         – offline processor tests
```

### How the graph is wired

- **Processing nodes** are native `pw_filter` clients (2 audio ports per channel, 32-bit
  float, real-time process callback). Parameters are lock-free atomics, so UI changes never
  block the audio thread. Their output is metered and FFT-analysed in the process callback.
- **Virtual devices** are daemon-side nodes created through PipeWire's `adapter` factory
  with `factory.name=support.null-audio-sink`, node virtualised and media class
  `Audio/Sink/Virtual` or `Audio/Source/Virtual`. This is the same mechanism PipeWire's
  own null sink module and WirePlumber use, so the devices get a real clock and are exposed
  to PulseAudio/ALSA/JACK application APIs automatically.
  - On the canvas a virtual speaker's **inputs** receive application audio and its
    **outputs** are the monitor (what you can route further).
  - A virtual microphone's **inputs** are where you feed processed audio and its
    **outputs** are what other applications record.
- **Connections** are created with the native `link-factory` and removed through the
  registry, exactly like `pw-link` does, but inside the application process.
- **Reconciliation**: the session stores user intent (nodes + edges). Whenever the PipeWire
  graph changes, edges are resolved to live ports and missing links are created (throttled),
  while live links between managed nodes are adopted. Nodes are referenced by their stable
  PipeWire `node.name`, so routing survives application restarts and device reconnects.
- Each processor is an independent class registered in `ProcessorFactory`; adding a new
  processor only requires implementing `Processor` and adding a descriptor.

### Files

- Config/session: `~/.config/pnm/session.json`
- Saved graphs: `~/.config/pnm/graphs/<name>.json`

## Usage tips

- Click **+ Add device** or any item in the sidebar to place a real PipeWire node on the
  canvas. Click **+ Add node** (or right-click the canvas) to add a processor.
- Drag from an output port to an input port to create a connection. Drop on empty space to
  cancel. Left-drag empty canvas to pan; mouse wheel to zoom; right-click for node/link
  actions.
- Create a virtual device with **Virtual device** in the toolbar, then feed it (for a
  microphone) from the end of your chain — the preset *Broadcast microphone* is a complete
  example: physical mic → gate → EQ → compressor → warmth → limiter → virtual mic.
- Select a node to open its parameters in the Inspector; double-click a slider to reset it.
- **Save graph** stores a reusable graph; saved graphs and presets are always one click away
  in the sidebar.

## Development hooks

For automated testing the following environment variables can drive the app:

| Variable | Effect |
| --- | --- |
| `PWM_SCREENSHOT=/path.png` | Save a `QWidget::grab()` screenshot after ~2.6s and quit |
| `PWM_DEMO_PRESET=<name>` | Apply a built-in preset on startup |
| `PWM_DEMO_VIRTUAL=sink\|source` | Create a demo virtual device on startup |
| `PWM_DEMO_E2E=<eq_dB\|direct>` | Build a virtual sink → EQ → gain → virtual source test chain |
| `PWM_DEMO_E2E_GAIN=<dB>` | Gain value for the E2E test chain |
| `PWM_THEME=light` | Start in the light theme |
| `PWM_DEMO_SELFTEST=1` | Exercise undo/redo/preset cycles and quit |
