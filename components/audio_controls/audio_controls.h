#pragma once
#include "esphome/core/component.h"
#include "esphome/components/smart_display/plugin_api.h"

namespace esphome::audio_controls {

static constexpr int MAX_STATIONS = 24;  // the ones picked in the editor and Music Assistant's library together
static constexpr int MAX_SPEAKERS = 8;   // the options s1 to s8 of the manifest

class RoomsTile;
class VolumePopup;

// One "play this there": free the speakers from groups they should leave, group the chosen ones, then start the station.
// It lives in the plugin and not in the tile, so turning the page halfway does not leave it half done.
struct Job {
  enum Step : uint8_t { NONE, JOIN, PLAY } step = NONE;
  uint32_t due = 0;
  bool together = false;
  int count = 0, first = 0;  // the first ones are one system's and the rest another's: two groups, as they cannot join
  char speakers[MAX_SPEAKERS][64];
  char uri[80];
};

class AudioControls : public Component, public tessera::Plugin {
 public:
  void setup() override;
  float get_setup_priority() const override { return setup_priority::DATA; }
  void on_interval(uint32_t now_ms) override;
  void on_message(JsonObjectConst message) override;

  void run(const Job &job);
  void cancel() { job_.step = Job::NONE; }
  // The stations saved in Music Assistant, as that speaker's own library lists them. The answer goes to `tile`.
  bool ask_library(RoomsTile *tile, const char *speaker);
  void forget(RoomsTile *tile);
  // The tile with a finger resting on a speaker, to hear when that has become a hold; nullptr for none.
  void rests(RoomsTile *tile) { resting_ = tile; }
  // One speaker's volume, in a popup over the page.
  void show_volume(const char *speaker, const char *name, int volume);
  void volume_heard(const char *speaker, int volume);
  VolumePopup *popup = nullptr;

 private:
  struct Ask {
    RoomsTile *tile{};
    uint32_t id = 0;
  };
  Job job_;
  Ask asks_[4];
  RoomsTile *resting_ = nullptr;
};

}  // namespace esphome::audio_controls
