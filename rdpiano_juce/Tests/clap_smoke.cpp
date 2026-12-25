// Minimal CLAP host: loads rdpiano_juce.clap, plays a note and checks that
// the plugin makes sound, goes quiet after the release, and survives a state
// save / load. Used by CI on every platform the CLAP is built for.
//
//   clap_smoke <path to rdpiano_juce.clap>     (exit 0 = pass)
//
// Build: c++ -std=c++17 -I <clap>/include clap_smoke.cpp [-ldl]
// (<clap> = clap-juce-extensions/clap-libs/clap)

#include <clap/clap.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#include <sys/stat.h>
#endif

static void *loadSymbol(const std::string &path, const char *name) {
#ifdef _WIN32
  HMODULE h = LoadLibraryA(path.c_str());
  if (!h) { printf("cannot load %s (error %lu)\n", path.c_str(), GetLastError()); return nullptr; }
  return (void *)GetProcAddress(h, name);
#else
  void *h = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
  if (!h) { printf("cannot load %s: %s\n", path.c_str(), dlerror()); return nullptr; }
  return dlsym(h, name);
#endif
}

// clap_host callbacks: nothing to do for a headless test
static const void *hostGetExtension(const clap_host *, const char *) { return nullptr; }
static void hostNoop(const clap_host *) {}
static bool g_wantsCallback = false;
static void hostRequestCallback(const clap_host *) { g_wantsCallback = true; }

struct EventList {
  std::vector<clap_event_note> notes;
  static uint32_t size(const clap_input_events *l) { return (uint32_t)((EventList *)l->ctx)->notes.size(); }
  static const clap_event_header *get(const clap_input_events *l, uint32_t i) {
    return &((EventList *)l->ctx)->notes[i].header;
  }
};
static bool outTryPush(const clap_output_events *, const clap_event_header *) { return true; }

struct Stream {  // in-memory clap_ostream / clap_istream
  std::vector<uint8_t> data;
  size_t pos = 0;
  static int64_t write(const clap_ostream *s, const void *buf, uint64_t n) {
    auto *self = (Stream *)s->ctx;
    self->data.insert(self->data.end(), (const uint8_t *)buf, (const uint8_t *)buf + n);
    return (int64_t)n;
  }
  static int64_t read(const clap_istream *s, void *buf, uint64_t n) {
    auto *self = (Stream *)s->ctx;
    uint64_t k = std::min<uint64_t>(n, self->data.size() - self->pos);
    memcpy(buf, self->data.data() + self->pos, (size_t)k);
    self->pos += (size_t)k;
    return (int64_t)k;
  }
};

int main(int argc, char **argv) {
  if (argc < 2) { printf("usage: clap_smoke <plugin.clap>\n"); return 2; }
  std::string bundle = argv[1], binary = bundle;
#ifdef __APPLE__
  struct stat st;
  if (stat(bundle.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
    std::string name = bundle.substr(bundle.find_last_of('/') + 1);
    name = name.substr(0, name.rfind('.'));
    binary = bundle + "/Contents/MacOS/" + name;
  }
#endif
  auto *entry = (const clap_plugin_entry *)loadSymbol(binary, "clap_entry");
  if (!entry) { printf("FAIL: no clap_entry\n"); return 1; }
  printf("CLAP %u.%u.%u entry\n", entry->clap_version.major, entry->clap_version.minor, entry->clap_version.revision);
  if (!entry->init(bundle.c_str())) { printf("FAIL: entry init\n"); return 1; }
  auto *factory = (const clap_plugin_factory *)entry->get_factory(CLAP_PLUGIN_FACTORY_ID);
  if (!factory || factory->get_plugin_count(factory) < 1) { printf("FAIL: no plugin factory\n"); return 1; }
  const clap_plugin_descriptor *desc = factory->get_plugin_descriptor(factory, 0);
  printf("plugin: %s (%s) by %s, version %s; features:", desc->name, desc->id, desc->vendor, desc->version);
  for (const char *const *f = desc->features; f && *f; f++) printf(" %s", *f);
  printf("\n");

  clap_host host = {};
  host.clap_version = CLAP_VERSION;
  host.name = "clap_smoke";
  host.vendor = "rdpiano";
  host.url = "";
  host.version = "1";
  host.get_extension = hostGetExtension;
  host.request_restart = hostNoop;
  host.request_process = hostNoop;
  host.request_callback = hostRequestCallback;

  const clap_plugin *plugin = factory->create_plugin(factory, &host, desc->id);
  if (!plugin || !plugin->init(plugin)) { printf("FAIL: create / init\n"); return 1; }

  const double rate = 48000;
  const uint32_t block = 256;
  if (!plugin->activate(plugin, rate, 1, block)) { printf("FAIL: activate\n"); return 1; }
  if (!plugin->start_processing(plugin)) { printf("FAIL: start_processing\n"); return 1; }

  std::vector<float> l(block), r(block);
  float *chans[2] = {l.data(), r.data()};
  clap_audio_buffer out = {};
  out.data32 = chans;
  out.channel_count = 2;
  EventList evs;
  clap_input_events in = {&evs, EventList::size, EventList::get};
  clap_output_events outEv = {nullptr, outTryPush};

  auto note = [&](uint16_t type, int16_t key, double vel) {
    clap_event_note n = {};
    n.header.size = sizeof n;
    n.header.time = 0;
    n.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
    n.header.type = type;
    n.note_id = -1;
    n.port_index = 0;
    n.channel = 0;
    n.key = key;
    n.velocity = vel;
    evs.notes.push_back(n);
  };
  int64_t steady = 0;
  // RMS of the output over `seconds`, with the given note events at the start
  auto run = [&](double seconds) {
    double sum = 0;
    long n = 0;
    for (long done = 0; done < (long)(seconds * rate); done += block) {
      clap_process p = {};
      p.steady_time = steady;
      p.frames_count = block;
      p.audio_outputs = &out;
      p.audio_outputs_count = 1;
      p.in_events = &in;
      p.out_events = &outEv;
      plugin->process(plugin, &p);
      evs.notes.clear();
      steady += block;
      for (uint32_t i = 0; i < block; i++) { sum += l[i] * l[i] + r[i] * r[i]; n += 2; }
      if (g_wantsCallback) { g_wantsCallback = false; plugin->on_main_thread(plugin); }
    }
    return 20 * std::log10(std::sqrt(sum / std::max(1L, n)) + 1e-12);
  };

  double boot = run(1.0);
  note(CLAP_EVENT_NOTE_ON, 60, 0.8);
  double held = run(1.0);
  note(CLAP_EVENT_NOTE_OFF, 60, 0.0);
  run(2.0);
  double after = run(1.0);
  printf("RMS: before the note %.1f dBFS, note held %.1f dBFS, 2 s after release %.1f dBFS\n", boot, held, after);

  bool ok = held > -50 && after < held - 30;

  // state round trip
  auto *state = (const clap_plugin_state *)plugin->get_extension(plugin, CLAP_EXT_STATE);
  if (state) {
    Stream s;
    clap_ostream os = {&s, Stream::write};
    clap_istream is = {&s, Stream::read};
    bool saved = state->save(plugin, &os);
    bool loaded = saved && state->load(plugin, &is);
    printf("state: saved %zu bytes, %s\n", s.data.size(), loaded ? "loaded back" : "FAILED");
    ok = ok && loaded && !s.data.empty();
    note(CLAP_EVENT_NOTE_ON, 64, 0.8);
    double again = run(1.0);
    printf("note after state load: %.1f dBFS\n", again);
    ok = ok && again > -50;
  } else {
    printf("FAIL: no state extension\n");
    ok = false;
  }

  plugin->stop_processing(plugin);
  plugin->deactivate(plugin);
  plugin->destroy(plugin);
  entry->deinit();
  printf("%s\n", ok ? "PASS" : "FAIL");
  return ok ? 0 : 1;
}
