#include "audio_controls.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

namespace esphome::audio_controls {

using tessera::Font;
namespace ui = tessera::ui;

static constexpr uint32_t ICON_CHECK = 0xF05E0, ICON_SPEAKER = 0xF04C3, ICON_SPEAKERS = 0xF0D38, ICON_STOP = 0xF04DB, ICON_DOWN = 0xF075E,
                          ICON_UP = 0xF075D;
static constexpr uint32_t GROUP_MS = 2000;      // how long speakers get to leave or form a group
static constexpr uint32_t AGAIN_MS = 8000;      // a speaker not in the group by then is asked once more
static constexpr uint32_t ALONE_MS = 16000;     // and one still silent by then gets its own stream
static constexpr uint32_t GIVE_UP_MS = 25000;   // and by then the station did not start
static constexpr uint32_t LIBRARY_MS = 600000;  // how often the saved stations are read again
static constexpr int VOLUME_STEP = 5;
static constexpr uint32_t REST_MS = 450;        // a finger that stays this long on a speaker holds it
static constexpr uint32_t HOLD_MS = 3000;       // how long a volume chosen here is shown before Home Assistant's own word counts

static void copy(char *to, size_t room, const char *from) {
  strncpy(to, from ? from : "", room - 1);
  to[room - 1] = '\0';
}

// The words of a translation with its {n} filled in.
static std::string with_number(std::string words, int n) {
  const size_t at = words.find("{n}");
  if (at != std::string::npos) words.replace(at, 3, std::to_string(n));
  return words;
}

static void play(const char *speaker, const char *uri) {
  JsonDocument d;
  d["media_content_id"] = uri;
  d["media_content_type"] = "music";
  tessera::action("media_player.play_media", speaker, d.as<JsonVariantConst>());
}

// Asks `leader` to take the speakers into its group, where all of them play the same stream in step.
static void join(const char *leader, const JsonDocument &members) {
  if (members["group_members"].size()) tessera::action("media_player.join", leader, members.as<JsonVariantConst>());
}

struct Station {
  char name[52];
  char uri[80];
};

struct Speaker {
  char entity[64];
  char name[52];
  bool known, there, playing, chosen;
  bool assistant;                  // it is Music Assistant's own, and not the same speaker as another integration has it
  int volume;                      // percent as shown, below 0 for none
  int told;                        // the same as Home Assistant last said it
  char group[MAX_SPEAKERS][64];    // the speakers it plays together with, itself among them; the first one leads
  int grouped;
  char station[52];                // what this screen started on it, "" for something else
};

// One speaker's volume: its name, the percentage between a softer and a louder key, and a bar to drag under them.
class VolumePopup : public tessera::Popup {
 public:
  VolumePopup(AudioControls *plugin, const char *speaker, const char *name, int volume) : plugin_(plugin), volume_(volume), told_(volume) {
    copy(speaker_, sizeof(speaker_), speaker);
    copy(title_, sizeof(title_), name);
    plugin_->popup = this;
  }
  ~VolumePopup() override {
    if (plugin_->popup == this) plugin_->popup = nullptr;
  }

  void open(const tessera::PopupContext &c) override {
    const int gap = ui::mm(3), title_h = ui::line_height(Font::TITLE), value_h = ui::line_height(Font::VALUE);
    name_ = ui::label(c.parent, Font::TITLE, theme::INK);
    lv_obj_set_pos(name_, 0, std::max(0, (c.key - title_h) / 2));
    lv_obj_set_width(name_, c.width - c.corner);
    ui::set_text(name_, title_);
    const int h = ui::mm(12), key_w = ui::mm(14), y = std::max(c.key, title_h) + gap;
    value_ = ui::label(c.parent, Font::VALUE, theme::INK);
    lv_obj_set_pos(value_, key_w, y + (h - value_h) / 2);
    lv_obj_set_width(value_, c.width - 2 * key_w);
    lv_obj_set_style_text_align(value_, LV_TEXT_ALIGN_CENTER, 0);

    for (int i = 0; i < 2; ++i) {
      key_x_[i] = i ? c.width - key_w : 0;
      key_[i] = ui::block(c.parent, theme::TRACK);
      lv_obj_set_pos(key_[i], key_x_[i], y);
      lv_obj_set_size(key_[i], key_w, h);
      ui::takes_taps(key_[i]);
      icon_[i] = ui::label(key_[i], Font::ICON_SMALL, theme::INK);
      ui::set_text(icon_[i], ui::icon(i ? ICON_UP : ICON_DOWN));
      lv_obj_align(icon_[i], LV_ALIGN_CENTER, 0, 0);
    }
    key_y_ = y, key_w_ = key_w, key_h_ = h;
    bar_w_ = c.width;
    bar_ = ui::block(c.parent, theme::TRACK);
    lv_obj_set_pos(bar_, 0, y + h + gap);
    lv_obj_set_size(bar_, bar_w_, h);
    lv_obj_set_style_clip_corner(bar_, true, 0);
    ui::takes_drag(bar_, tessera::Drags::ACROSS);
    fill_ = ui::block(bar_, theme::ACCENT);
    lv_obj_set_style_radius(fill_, 0, 0);
    lv_obj_set_pos(fill_, 0, 0);
    grip_ = ui::block(fill_, theme::ON_ACCENT);
    lv_obj_set_size(grip_, ui::mm(1) * 3 / 4, h / 2);
    lv_obj_align(grip_, LV_ALIGN_RIGHT_MID, -ui::mm(1), 0);
    paint();
  }

  void on_theme() override { paint(); }
  bool tap_repeats() override { return key_at() >= 0; }

  // A key is for the last few percent.
  void on_tap() override {
    const int key = key_at();
    if (key >= 0) set(volume_ + (key ? 1 : -1));
  }

  void on_drag(const tessera::Drag &d) override {
    using D = tessera::Drag;
    if (d.phase == D::DOWN) {
      dragging_ = true;
      return;
    }
    if (d.phase == D::LOST) {
      dragging_ = false;
      volume_ = told_;
      return paint();
    }
    const int to = std::clamp((d.at.x * 100 / std::max(1, bar_w_) + VOLUME_STEP / 2) / VOLUME_STEP * VOLUME_STEP, 0, 100);
    if (d.phase == D::MOVE) {
      ui::detent(d, to, 0, 100);
      if (to != volume_) volume_ = to, paint();
      return;
    }
    dragging_ = false;
    set(to);
  }

  void heard(const char *speaker, int volume) {
    if (strcmp(speaker, speaker_) != 0 || volume < 0) return;
    told_ = volume;
    if (dragging_ || volume_ == volume) return;
    volume_ = volume;
    paint();
  }

 private:
  int key_at() const {
    const tessera::Point p = tessera::tap_point();
    for (int i = 0; i < 2; ++i)
      if (p.x >= key_x_[i] && p.x < key_x_[i] + key_w_ && p.y >= key_y_ && p.y < key_y_ + key_h_) return i;
    return -1;
  }
  void set(int to) {
    volume_ = std::clamp(to, 0, 100);
    paint();
    if (volume_ != told_) tessera::wish(speaker_, tessera::Wish::VOLUME, std::to_string(volume_));
  }
  void paint() {
    if (!bar_) return;
    ui::set_color(name_, theme::INK);
    ui::set_color(value_, theme::INK);
    ui::set_text(value_, std::to_string(volume_) + "%");
    const lv_color_t soft = lv_color_mix(ui::color(theme::INK), ui::card_color(), 26);
    lv_obj_set_style_bg_color(bar_, soft, 0);
    lv_obj_set_style_bg_color(fill_, ui::color(theme::ACCENT), 0);
    lv_obj_set_style_bg_color(grip_, ui::color(theme::ON_ACCENT), 0);
    // At nothing the grip still shows where to take it.
    const int least = ui::mm(3);
    lv_obj_set_size(fill_, least + (bar_w_ - least) * volume_ / 100, key_h_);
    for (int i = 0; i < 2; ++i) {
      lv_obj_set_style_bg_color(key_[i], soft, 0);
      ui::set_color(icon_[i], volume_ == (i ? 100 : 0) ? theme::MUTED : theme::INK);
    }
  }

  AudioControls *plugin_;
  char speaker_[64], title_[52];
  int volume_, told_, bar_w_ = 0, key_x_[2]{}, key_y_ = 0, key_w_ = 0, key_h_ = 0;
  bool dragging_ = false;
  lv_obj_t *name_{}, *value_{}, *bar_{}, *fill_{}, *grip_{}, *key_[2]{}, *icon_[2]{};
};

class RoomsTile : public tessera::Tile {
 public:
  explicit RoomsTile(AudioControls *plugin) : plugin_(plugin) {}
  ~RoomsTile() override {
    plugin_->forget(this);
    if (down_ >= 0) plugin_->rests(nullptr);
  }

  void create(const tessera::TileContext &c) override {
    together_ = c.options["together"] | true;
    library_ = c.options["library"] | true;
    for (JsonObjectConst pick : c.options["stations"].as<JsonArrayConst>()) {
      const char *id = pick["value"] | "";
      if (!id[0] || stations_n_ >= MAX_STATIONS) continue;
      Station &s = stations_[stations_n_++];
      copy(s.name, sizeof(s.name), pick["label"] | "");
      snprintf(s.uri, sizeof(s.uri), "media-source://radio_browser/%s", id);
    }
    picked_n_ = stations_n_;
    for (int i = 0; i < MAX_SPEAKERS; ++i) {
      char key[4];
      snprintf(key, sizeof(key), "s%d", i + 1);
      const char *entity = c.options[key] | "";
      bool twice = false;
      for (int j = 0; j < speakers_n_; ++j) twice |= strcmp(speakers_[j].entity, entity) == 0;
      if (!entity[0] || twice) continue;
      copy(speakers_[speakers_n_].entity, sizeof(Speaker::entity), entity);
      slot_[speakers_n_++] = i + 1;
    }

    // Two columns, stations and speakers, each with its keys at the foot: play under the one, volume and stop under
    // the other.
    const int w = c.width, h = c.height, gutter = ui::mm(4), gap = ui::mm(1) + ui::px(2);
    const int left_w = (w - gutter) * (w < ui::mm(110) ? 48 : speakers_n_ > List::ROOMY ? 50 : 56) / 100, right_x = left_w + gutter, right_w = w - right_x;
    const int title_h = ui::line_height(Font::TITLE), key_h = ui::mm(10);
    const int top = title_h + ui::mm(2), foot = h - key_h, room = foot - ui::mm(3) - top;

    small_ = room < ui::mm(18) || right_w < ui::mm(30);
    if (small_) {
      said_ = ui::text(c.parent, Font::BODY, theme::INK);
      lv_obj_set_size(said_, w, h);
      ui::set_text(said_, plugin_->text("larger"));
      return;
    }
    lv_obj_t *title = title_[0] = ui::label(c.parent, Font::TITLE, theme::INK);
    lv_obj_set_width(title, left_w);
    ui::set_text(title, plugin_->text("stations"));
    title = title_[1] = ui::label(c.parent, Font::TITLE, theme::INK);
    lv_obj_set_pos(title, right_x, 0);
    lv_obj_set_width(title, right_w);
    ui::set_text(title, plugin_->text("speakers"));

    left_.make(c.parent, 0, top, left_w, room, left_w >= ui::mm(58) ? 2 : 1, false, false);
    right_.make(c.parent, right_x, top, right_w, room, right_w >= ui::mm(56) ? 2 : 1, true, all_row());

    play_.make(c.parent, 0, foot, left_w, key_h, Font::BODY_LARGE);
    // The key with words gets the room they need; the ones with an icon share the rest.
    const std::string match = plugin_->text("match");
    const size_t half = match.find('\n');
    const int words = std::max(ui::text_width(match.substr(0, half), Font::BODY),
                               half == std::string::npos ? 0 : ui::text_width(match.substr(half + 1), Font::BODY));
    const int wide = std::max((right_w - 3 * gap) / 4, words + 2 * ui::mm(2)), icon_w = (right_w - 3 * gap - wide) / 3;
    int at = right_x;
    const uint32_t icons[4] = {ICON_DOWN, ICON_UP, 0, ICON_STOP};  // no icon says "one volume": that key has words
    for (int i = 0; i < 4; ++i) {
      Key &key = controls_[i];
      key.make(c.parent, at, foot, icons[i] ? icon_w : wide, key_h, icons[i] ? Font::ICON_SMALL : Font::BODY);
      at += key.w + gap;
      if (icons[i]) {
        ui::set_text(key.word, ui::icon(icons[i]));
        continue;
      }
      lv_obj_set_size(key.word, wide - 2 * ui::px(2), 2 * ui::line_height(Font::BODY));
      ui::set_text(key.word, match);
      lv_obj_align(key.word, LV_ALIGN_CENTER, 0, 0);
    }
    paint();
  }

  void on_state(JsonObjectConst data) override {
    JsonObjectConst entities = data["entities"];
    bool heard = false;
    for (int i = 0; i < speakers_n_; ++i) {
      Speaker &s = speakers_[i];
      char key[4];
      snprintf(key, sizeof(key), "s%d", slot_[i]);
      JsonObjectConst e = entities[key];
      const char *state = e["state"] | "";
      s.known = state[0] != '\0';
      heard |= s.known;
      s.there = s.known && strcmp(state, "unavailable") != 0 && strcmp(state, "unknown") != 0;
      s.playing = strcmp(state, "playing") == 0 || strcmp(state, "buffering") == 0;
      copy(s.name, sizeof(s.name), e["name"] | s.entity);
      JsonObjectConst a = e["attributes"];
      s.told = a["volume_level"].is<float>() ? static_cast<int>(a["volume_level"].as<float>() * 100.0f + 0.5f) : -1;
      if (!held_ || s.told < 0) s.volume = s.told;
      plugin_->volume_heard(s.entity, s.told);
      s.assistant = !(a["mass_player_type"] | std::string()).empty();
      s.grouped = 0;
      for (JsonVariantConst member : a["group_members"].as<JsonArrayConst>())
        if (s.grouped < MAX_SPEAKERS) copy(s.group[s.grouped++], sizeof(s.group[0]), member | "");
      if (!s.playing && !starting_) s.station[0] = '\0';
    }
    // The first time: what plays already is chosen, and so is an only speaker.
    if (heard && !seen_) {
      seen_ = true;
      for (int i = 0; i < speakers_n_; ++i) speakers_[i].chosen = speakers_[i].there && (speakers_[i].playing || speakers_n_ == 1);
    }
    if (starting_ && all_play() && (!together_ || !apart())) starting_ = false;
    paint();
  }

  void on_tick(uint32_t) override {
    const uint32_t now = millis();
    if (fresh_) fresh_ = false, paint();
    if (library_ && speakers_n_ && !small_ && (!asked_at_ || now - asked_at_ > LIBRARY_MS)) {
      // Any speaker that is there can list the library; the first is as good as another.
      for (int i = 0; i < speakers_n_; ++i)
        if (speakers_[i].there) {
          if (plugin_->ask_library(this, speakers_[i].entity)) asked_at_ = now | 1;
          break;
        }
    }
    if (held_ && now - held_at_ > HOLD_MS) {
      held_ = false;
      for (int i = 0; i < speakers_n_; ++i) speakers_[i].volume = speakers_[i].told;
      paint();
    }
    if (failed_ && now - failed_at_ > 6000) failed_ = false, paint();
    if (!starting_) return;
    const uint32_t passed = now - started_at_;
    bool some = false;
    for (int i = 0; i < speakers_n_; ++i) some |= speakers_[i].chosen && speakers_[i].playing;
    if (together_ && !again_ && passed > AGAIN_MS) {
      again_ = true;
      // Whoever is not with its leader yet: a speaker that was busy when the group was made.
      for (const bool kind : {true, false}) {
        const Speaker *head = leader(kind);
        if (!head) continue;
        JsonDocument d;
        JsonArray members = d["group_members"].to<JsonArray>();
        for (int i = 0; i < speakers_n_; ++i)
          if (alone(speakers_[i]) && speakers_[i].assistant == kind) members.add(std::string(speakers_[i].entity));
        join(head->entity, d);
      }
    }
    if (passed > GIVE_UP_MS) {
      starting_ = false;
      apart_ = some && together_ ? apart() : 0;
      if (!some || apart_) failed_ = true, failed_at_ = now;
      paint();
    } else if (passed > ALONE_MS && some && !alone_) {
      alone_ = true;
      for (int i = 0; i < speakers_n_; ++i)
        if (speakers_[i].chosen && speakers_[i].there && !speakers_[i].playing) play(speakers_[i].entity, started_uri_);
    }
  }

  void on_theme() override { paint(); }

  // Only the volume and the pages take taps that follow each other fast.
  bool tap_repeats() override {
    if (small_) return false;
    const tessera::Point p = tessera::tap_point();
    return controls_[0].hit(p) || controls_[1].hit(p) || left_.step(p) || right_.step(p);
  }

  void on_tap() override {
    if (small_) return;
    const tessera::Point p = tessera::tap_point();
    for (List *list : {&left_, &right_})
      if (const int step = list->step(p)) {
        list->page += step;
        return paint();
      }
    int i = left_.hit(p);
    if (i >= 0) {
      station_ = i;
      failed_ = false;
      return paint();
    }
    if (play_.hit(p)) return start();
    if (controls_[0].hit(p)) return louder(-VOLUME_STEP);
    if (controls_[1].hit(p)) return louder(VOLUME_STEP);
    if (controls_[2].hit(p)) return match();
    if (controls_[3].hit(p)) return stop();
  }

  // The speakers' keys take the finger as a drag, the one way to hear that it rests there: let go soon it is a tap, and
  // held it opens that speaker's volume (rested, while the finger is still down).
  void on_drag(const tessera::Drag &d) override {
    using D = tessera::Drag;
    if (d.phase == D::DOWN) {
      down_ = right_.thing(d.part);
      down_at_ = millis();
      plugin_->rests(this);
      // The key darkens under the finger, as the others do.
      if (down_ >= 0) lv_obj_set_style_bg_color(d.part, lv_color_mix(ui::color(theme::INK), lv_obj_get_style_bg_color(d.part, LV_PART_MAIN), 30), 0);
      return;
    }
    if (down_ < 0) return;
    const bool far = std::abs(d.at.x - d.from.x) > ui::mm(3) || std::abs(d.at.y - d.from.y) > ui::mm(3);
    if (d.phase == D::MOVE && !far) return;
    const int thing = down_;
    down_ = -1;
    plugin_->rests(nullptr);
    if (d.phase == D::UP && !far) return pick(thing);
    paint();
  }

  // Every 250 ms while a finger is on a speaker.
  void rested(uint32_t now) {
    if (down_ < 0 || now - down_at_ < REST_MS) return;
    const int at = down_ - all_row();
    // Nothing of its own to hold on All speakers or one without a volume: the lift is a tap then.
    if (at < 0 || at >= speakers_n_ || !speakers_[at].there || speakers_[at].volume < 0) return;
    down_ = -1;
    plugin_->rests(nullptr);
    held_ = false;
    const Speaker &s = speakers_[at];
    paint();
    plugin_->show_volume(s.entity, s.name[0] ? s.name : s.entity, s.volume);
  }

  // A tap on a speaker, or on all of them.
  void pick(int i) {
    if (i >= 0) {
      if (all_row() && i == 0) {
        // Every speaker that is online, and the picked station plays there at once; none when they are chosen already.
        const bool on = !all_chosen();
        for (int k = 0; k < speakers_n_; ++k) speakers_[k].chosen = on && of_all(speakers_[k]);
        if (on && station_ >= 0) return start();
      } else {
        Speaker &s = speakers_[i - all_row()];
        if (s.there) s.chosen = !s.chosen;
      }
      failed_ = false;
      return paint();
    }
  }

  // Music Assistant's saved stations, under the ones picked in the editor.
  void on_library(JsonObjectConst result) {
    char chosen[sizeof(Station::uri)] = "";
    if (station_ >= 0) copy(chosen, sizeof(chosen), stations_[station_].uri);
    stations_n_ = picked_n_;
    for (JsonPairConst speaker : result)
      for (JsonObjectConst child : speaker.value()["children"].as<JsonArrayConst>()) {
        const char *uri = child["media_content_id"] | "", *name = child["title"] | "";
        if (!uri[0] || !name[0] || !(child["can_play"] | true) || stations_n_ >= MAX_STATIONS) continue;
        Station &s = stations_[stations_n_++];
        copy(s.name, sizeof(s.name), name);
        copy(s.uri, sizeof(s.uri), uri);
      }
    station_ = -1;
    for (int i = 0; i < stations_n_; ++i)
      if (chosen[0] && strcmp(stations_[i].uri, chosen) == 0) station_ = i;
    fresh_ = true;  // painted by on_tick: only in a call of the tile's own can a new key be given its taps
  }

 private:
  // A key: a soft block with a word or an icon in its middle.
  struct Key {
    int x = 0, y = 0, w = 0, h = 0;
    lv_obj_t *back{}, *word{};
    void make(lv_obj_t *parent, int x_, int y_, int w_, int h_, Font font) {
      x = x_, y = y_, w = w_, h = h_;
      back = ui::block(parent, theme::TRACK);
      lv_obj_set_pos(back, x, y);
      lv_obj_set_size(back, w, h);
      ui::takes_taps(back);
      word = ui::label(back, font, theme::INK);
      lv_obj_set_width(word, w - 2 * ui::mm(3));
      lv_obj_set_style_text_align(word, LV_TEXT_ALIGN_CENTER, 0);
      lv_obj_align(word, LV_ALIGN_CENTER, 0, 0);
    }
    bool hit(const tessera::Point &p) const { return back && p.x >= x && p.x < x + w && p.y >= y && p.y < y + h; }
  };

  // One row of a column: its block, a name, and for a speaker an icon and a quiet line.
  struct Row {
    int x = 0, y = 0, w = 0;
    lv_obj_t *back{}, *icon{}, *name{}, *line{};
  };

  // A column of rows, with the screen's own pager under it when there are more than fit.
  struct List {
    static constexpr int MAX_ROWS = 16;
    static constexpr int ROOMY = 5;  // more things than this get the smaller keys, two beside each other
    lv_obj_t *parent{}, *pager{};
    int x = 0, y = 0, w = 0, h = 0, most_columns = 1, columns = 0, row_w = 0, row_h = 0, fits = 0, page = 0, count = -1;
    bool two_lines = false, head = false, wide = false;  // the first thing is a head; it has a line of its own now
    Row rows[MAX_ROWS];
    int made = 0;

    void make(lv_obj_t *p, int x_, int y_, int w_, int h_, int columns_, bool two, bool head_) {
      parent = p, x = x_, y = y_, w = w_, h = h_, most_columns = columns_, two_lines = two, head = head_;
      pager = ui::pager(parent);
      lv_obj_set_size(pager, w, ui::mm(8));
      lv_obj_set_pos(pager, x, y + h - ui::mm(8));
    }
    // Lays the rows out for this many things, when that number changed.
    void set_count(int n) {
      if (n != count) {
        count = n;
        const int gap = ui::mm(1) + ui::px(2);
        const int least = std::max<int>(ui::mm(8), two_lines ? ui::line_height(Font::BODY_LARGE) + ui::line_height(Font::BODY) + ui::px(4) : 0);
        const auto in = [&](int room) { return std::max(1, (room + gap) / (least + gap)); };
        columns = n - head > ROOMY || n > in(h) ? most_columns : 1;
        const bool paged = n > in(h) * columns;
        wide = head && columns > 1 && 1 + (n - 1 + columns - 1) / columns <= in(h);
        const int room = paged ? h - ui::mm(9) : h;
        const int down = std::min(in(room), MAX_ROWS / columns);
        fits = down * columns;
        const int used = paged ? down : std::max(1, (n + wide * (columns - 1) + columns - 1) / columns);
        row_h = std::clamp((room - (used - 1) * gap) / used, least, std::max<int>(least, ui::mm(13)));
        row_w = (w - (columns - 1) * gap) / columns;
        for (int i = 0; i < std::min(fits, n); ++i) place(i, gap);
      }
      const int pages = std::max(1, (n + fits - 1) / fits);
      page = std::clamp(page, 0, pages - 1);
      ui::set_pages(pager, page, pages);
      for (int i = 0; i < made; ++i) hidden(rows[i], i >= fits || page * fits + i >= n);
    }
    void place(int i, int gap) {
      Row &r = rows[i];
      if (i >= made) {
        r.back = ui::block(parent, theme::TRACK);
        if (two_lines) ui::takes_drag(r.back, tessera::Drags::UP_DOWN);
        else ui::takes_taps(r.back);
        r.name = ui::label(r.back, Font::BODY_LARGE, theme::INK);
        if (two_lines) {
          r.icon = ui::label(r.back, Font::ICON_SMALL, theme::MUTED);
          r.line = ui::label(r.back, Font::BODY, theme::MUTED);
        }
        made = i + 1;
      }
      const int cell = wide && i ? i + columns - 1 : i;
      r.w = wide && !i ? w : row_w;
      r.x = x + (cell % columns) * (row_w + gap);
      r.y = y + (cell / columns) * (row_h + gap);
      lv_obj_set_pos(r.back, r.x, r.y);
      lv_obj_set_size(r.back, r.w, row_h);
      const bool tight = two_lines && columns > 1;
      const int air = tight ? ui::mm(1) + ui::px(4) : ui::mm(2) + ui::px(3), name_h = ui::line_height(Font::BODY_LARGE);
      if (!two_lines) {
        lv_obj_set_pos(r.name, air, (row_h - name_h) / 2);
        lv_obj_set_width(r.name, row_w - 2 * air);
        return;
      }
      const int icon = ui::line_height(Font::ICON_SMALL), text_x = air + icon + ui::mm(tight ? 1 : 2);
      const int line_h = ui::line_height(Font::BODY), text_y = (row_h - name_h - line_h) / 2;
      lv_obj_set_pos(r.icon, air, (row_h - icon) / 2);
      lv_obj_set_pos(r.name, text_x, text_y);
      lv_obj_set_width(r.name, r.w - text_x - air);
      lv_obj_set_pos(r.line, text_x, text_y + name_h);
      lv_obj_set_width(r.line, r.w - text_x - air);
    }
    static void hidden(Row &r, bool on) {
      if (on) lv_obj_add_flag(r.back, LV_OBJ_FLAG_HIDDEN);
      else lv_obj_remove_flag(r.back, LV_OBJ_FLAG_HIDDEN);
    }
    // Tessera's pager takes every tap from its top down, as it usually stands on a tile's foot. Here keys stand under it
    // and a second list beside it, so only a tap on the pager itself counts.
    int step(const tessera::Point &p) const {
      const int foot = y + h;
      return p.x >= x && p.x < x + w && p.y >= foot - ui::mm(8) && p.y < foot ? ui::pager_step(pager) : 0;
    }
    // The number of the thing this block shows, -1 for none.
    int thing(const lv_obj_t *back) const {
      for (int i = 0; i < std::min(made, fits); ++i)
        if (rows[i].back == back) return page * fits + i < count ? page * fits + i : -1;
      return -1;
    }
    // What the finger is on: the number of the thing, -1 for none.
    int hit(const tessera::Point &p) const {
      for (int i = 0; i < std::min(made, fits); ++i) {
        const int thing = page * fits + i;
        if (thing < count && p.x >= rows[i].x && p.x < rows[i].x + rows[i].w && p.y >= rows[i].y && p.y < rows[i].y + row_h) return thing;
      }
      return -1;
    }
  };

  static void ground(lv_obj_t *back, bool lit) {
    lv_obj_set_style_bg_color(back, lit ? ui::color(theme::ACCENT) : lv_color_mix(ui::color(theme::INK), ui::card_color(), 26), 0);
  }

  // The first row of the speakers is all of them, when there is more than one.
  int all_row() const { return speakers_n_ > 1 ? 1 : 0; }
  // What "All speakers" means: every one in the list that is online.
  bool of_all(const Speaker &s) const { return s.there; }
  int present() const {
    int n = 0;
    for (int i = 0; i < speakers_n_; ++i) n += of_all(speakers_[i]);
    return n;
  }
  bool all_chosen() const {
    for (int i = 0; i < speakers_n_; ++i)
      if (of_all(speakers_[i]) != (speakers_[i].chosen && speakers_[i].there)) return false;
    return present() > 0;
  }
  int chosen() const {
    int n = 0;
    for (int i = 0; i < speakers_n_; ++i) n += speakers_[i].chosen && speakers_[i].there;
    return n;
  }
  // Whether the list holds Music Assistant's speakers and other ones: those cannot play in step.
  bool mixed() const {
    bool ours = false, others = false;
    for (int i = 0; i < speakers_n_; ++i)
      if (speakers_[i].there) (speakers_[i].assistant ? ours : others) = true;
    return ours && others;
  }
  // The chosen speaker that leads its system's group: one that leads a group already, else the first.
  const Speaker *leader(bool assistant) const {
    const Speaker *first = nullptr;
    for (int i = 0; i < speakers_n_; ++i) {
      const Speaker &s = speakers_[i];
      if (!s.chosen || !s.there || s.assistant != assistant) continue;
      if (s.grouped > 1 && strcmp(s.group[0], s.entity) == 0) return &s;
      if (!first) first = &s;
    }
    return first;
  }
  // A chosen speaker that is not in the group of its leader.
  bool alone(const Speaker &s) const {
    if (!s.chosen || !s.there) return false;
    const Speaker *head = leader(s.assistant);
    if (head == &s) return false;
    for (int g = 0; g < head->grouped; ++g)
      if (strcmp(head->group[g], s.entity) == 0) return false;
    return true;
  }
  // How many chosen speakers do not play in step with the first.
  int apart() const {
    int n = 0, ours = 0, others = 0;
    for (int i = 0; i < speakers_n_; ++i) {
      if (!speakers_[i].chosen || !speakers_[i].there) continue;
      ++(speakers_[i].assistant ? ours : others);
      n += alone(speakers_[i]);
    }
    return n + (ours ? others : 0);
  }
  bool all_play() const {
    for (int i = 0; i < speakers_n_; ++i)
      if (speakers_[i].chosen && speakers_[i].there && !speakers_[i].playing) return false;
    // A station that was playing before says "playing" at once: give the change a moment.
    return millis() - started_at_ > 3 * GROUP_MS;
  }
  int index_of(const char *entity) const {
    for (int i = 0; i < speakers_n_; ++i)
      if (strcmp(speakers_[i].entity, entity) == 0) return i;
    return -1;
  }
  bool is_chosen(const char *entity) const {
    const int i = index_of(entity);
    return i >= 0 && speakers_[i].chosen && speakers_[i].there;
  }
  static void act_on(const char *action, const JsonDocument &d) {
    if (d["entity_id"].size()) tessera::action(action, "", d.as<JsonVariantConst>());
  }

  void start() {
    if (station_ < 0 || !chosen()) return;
    Job job;
    job.together = together_;
    copy(job.uri, sizeof(job.uri), stations_[station_].uri);
    // A group that also holds speakers nobody chose: they leave it when a chosen one leads, else the chosen ones do.
    JsonDocument leave;
    JsonArray leaving = leave["entity_id"].to<JsonArray>();
    const auto leaves = [&](const char *entity) {
      for (JsonVariantConst l : leaving)
        if (strcmp(l | "", entity) == 0) return;
      leaving.add(std::string(entity));
    };
    for (int turn = 0; turn < 2 * speakers_n_; ++turn) {
      Speaker &s = speakers_[turn % speakers_n_];
      const bool ours = turn < speakers_n_;  // Music Assistant's first, then the others
      if (!s.chosen || !s.there || s.assistant != ours) continue;
      job.first += ours;
      copy(job.speakers[job.count++], sizeof(job.speakers[0]), s.entity);
      copy(s.station, sizeof(s.station), stations_[station_].name);
      bool strangers = false;
      for (int g = 0; g < s.grouped; ++g) strangers |= !is_chosen(s.group[g]);
      if (!strangers) continue;
      if (!is_chosen(s.group[0])) leaves(s.entity);
      else
        for (int g = 0; g < s.grouped; ++g)
          if (!is_chosen(s.group[g])) leaves(s.group[g]);
    }
    // Who leads goes first in its group.
    for (const bool kind : {true, false})
      if (const Speaker *head = leader(kind))
        for (int k = kind ? 1 : job.first + 1; k < job.count; ++k)
          if (strcmp(job.speakers[k], head->entity) == 0) std::swap(job.speakers[k], job.speakers[kind ? 0 : job.first]);
    const bool wait = leaving.size() > 0;
    act_on("media_player.unjoin", leave);
    job.step = job.together && job.count > 1 ? Job::JOIN : Job::PLAY;
    job.due = millis() + (wait ? GROUP_MS : 0);
    plugin_->run(job);
    copy(started_uri_, sizeof(started_uri_), job.uri);
    started_at_ = millis();
    starting_ = true;
    alone_ = again_ = failed_ = false;
    paint();
  }

  void stop() {
    // A speaker that plays along with ones nobody chose leaves them; the others stop.
    JsonDocument leave, quiet;
    JsonArray leaving = leave["entity_id"].to<JsonArray>(), stopping = quiet["entity_id"].to<JsonArray>();
    for (int i = 0; i < speakers_n_; ++i) {
      const Speaker &s = speakers_[i];
      if (!s.chosen || !s.there || !(s.playing || starting_)) continue;
      bool strangers = false;
      for (int g = 0; g < s.grouped; ++g) strangers |= !is_chosen(s.group[g]);
      (strangers ? leaving : stopping).add(std::string(s.entity));
    }
    plugin_->cancel();
    starting_ = false;
    act_on("media_player.unjoin", leave);
    act_on("media_player.media_stop", quiet);
    paint();
  }

  // Every speaker that is online to one volume: their average, so nothing jumps to the loudest one's.
  void match() {
    int sum = 0, n = 0;
    for (int i = 0; i < speakers_n_; ++i)
      if (speakers_[i].there && speakers_[i].volume >= 0) sum += speakers_[i].volume, ++n;
    if (n < 2) return;
    int to[MAX_SPEAKERS];
    for (int i = 0; i < speakers_n_; ++i) to[i] = speakers_[i].there && speakers_[i].volume >= 0 ? (sum + n / 2) / n : -1;
    volumes(to);
  }

  void louder(int by) {
    int to[MAX_SPEAKERS];
    for (int i = 0; i < speakers_n_; ++i) {
      const Speaker &s = speakers_[i];
      to[i] = s.chosen && s.there && s.volume >= 0 ? std::clamp(s.volume + by, 0, 100) : -1;
    }
    volumes(to);
  }

  // Sets each speaker's volume in percent, -1 for one to leave alone. Not with tessera::wish: the screen holds six wishes
  // at once and drops the first for a seventh. Speakers that go to one level go in one action.
  void volumes(int *to) {
    for (int i = 0; i < speakers_n_; ++i) {
      const int level = to[i];
      if (level < 0) continue;
      JsonDocument d;
      JsonArray who = d["entity_id"].to<JsonArray>();
      for (int j = i; j < speakers_n_; ++j) {
        if (to[j] != level) continue;
        to[j] = -1;
        if (speakers_[j].volume == level) continue;
        speakers_[j].volume = level;
        who.add(std::string(speakers_[j].entity));
      }
      char text[8];
      snprintf(text, sizeof(text), "%d.%02d", level / 100, level % 100);
      d["volume_level"] = std::string(text);
      act_on("media_player.volume_set", d);
    }
    held_ = true;
    held_at_ = millis();
    paint();
  }

  void paint() {
    if (small_) return ui::set_color(said_, theme::INK);
    for (lv_obj_t *t : title_) ui::set_color(t, theme::INK);

    left_.set_count(stations_n_);
    for (int i = 0; i < std::min(left_.made, left_.fits); ++i) {
      const int at = left_.page * left_.fits + i;
      if (at >= stations_n_) break;
      const bool lit = at == station_;
      Row &r = left_.rows[i];
      ground(r.back, lit);
      ui::set_color(r.name, lit ? theme::ON_ACCENT : theme::INK);
      const int wide = left_.row_w - 2 * (ui::mm(2) + ui::px(3));
      ui::set_font(r.name, ui::text_width(stations_[at].name, Font::BODY_LARGE) <= wide ? Font::BODY_LARGE : Font::BODY);
      ui::set_text(r.name, stations_[at].name);
      lv_obj_align(r.name, LV_ALIGN_LEFT_MID, ui::mm(2) + ui::px(3), 0);
    }

    right_.set_count(speakers_n_ + all_row());
    bool plays = false, level = false;
    const bool mix = mixed();
    for (int i = 0; i < speakers_n_; ++i) {
      plays |= speakers_[i].chosen && speakers_[i].there && speakers_[i].playing;
      level |= speakers_[i].chosen && speakers_[i].there && speakers_[i].volume >= 0;
    }
    for (int i = 0; i < std::min(right_.made, right_.fits); ++i) {
      const int at = right_.page * right_.fits + i - all_row();
      if (at >= speakers_n_) break;
      const bool all = at < 0;
      const Speaker &s = speakers_[std::max(at, 0)];
      const bool there = all ? present() > 0 : s.there;
      const bool lit = there && (all ? all_chosen() : s.chosen);
      Row &r = right_.rows[i];
      ground(r.back, lit);
      ui::set_color(r.name, lit ? theme::ON_ACCENT : there ? theme::INK : theme::MUTED);
      ui::set_color(r.line, lit ? theme::ON_ACCENT : theme::MUTED);
      ui::set_color(r.icon, lit ? theme::ON_ACCENT : theme::MUTED);
      ui::set_text(r.icon, ui::icon(lit ? ICON_CHECK : all ? ICON_SPEAKERS : ICON_SPEAKER));
      if (all) {
        ui::set_font(r.name, Font::BODY_LARGE);
        ui::set_text(r.name, plugin_->text("all"));
        ui::set_text(r.line, with_number(plugin_->text("online"), present()));
        continue;
      }
      const char *name = s.name[0] ? s.name : s.entity;
      ui::set_font(r.name, ui::text_width(name, Font::BODY_LARGE) <= lv_obj_get_style_width(r.name, LV_PART_MAIN) ? Font::BODY_LARGE : Font::BODY);
      ui::set_text(r.name, name);
      std::string line = !s.known ? "" : !s.there ? plugin_->text("offline") : !s.playing ? plugin_->text("quiet")
                         : s.station[0] ? s.station : plugin_->text("playing");
      if (s.there && s.volume >= 0) line = std::to_string(s.volume) + "%  ·  " + line;
      if (s.there && !s.assistant && together_ && mix) line = plugin_->text("other");  // why it will not play in step
      ui::set_text(r.line, line);
    }

    // The large key says what it will do, or what is still to choose.
    const int n = chosen();
    const bool ready = station_ >= 0 && n > 0;
    ground(play_.back, ready && !starting_);
    ui::set_color(play_.word, ready && !starting_ ? theme::ON_ACCENT : theme::INK);
    std::string words;
    if (!speakers_n_) words = plugin_->text("no_speakers");
    else if (!stations_n_) words = plugin_->text("no_stations");
    else if (failed_) words = apart_ ? with_number(plugin_->text("apart"), apart_) : plugin_->text("failed");
    else if (starting_) words = plugin_->text("starting");
    else if (station_ < 0) words = plugin_->text("pick_station");
    else if (!n) words = plugin_->text("pick_speaker");
    else words = n == 1 ? std::string(plugin_->text("play_one")) : with_number(plugin_->text("play_more"), n);
    ui::set_font(play_.word, ui::text_width(words, Font::BODY_LARGE) <= play_.w - 2 * ui::mm(3) ? Font::BODY_LARGE : Font::BODY);
    ui::set_text(play_.word, words);
    int levels = 0;
    for (int i = 0; i < speakers_n_; ++i) levels += speakers_[i].there && speakers_[i].volume >= 0;
    for (int i = 0; i < 4; ++i) {
      ground(controls_[i].back, false);
      ui::set_color(controls_[i].word, (i < 2 ? level : i == 2 ? levels > 1 : plays || starting_) ? theme::INK : theme::MUTED);
    }
  }

  AudioControls *plugin_;
  Station stations_[MAX_STATIONS]{};
  Speaker speakers_[MAX_SPEAKERS]{};
  int slot_[MAX_SPEAKERS]{};
  int stations_n_ = 0, picked_n_ = 0, speakers_n_ = 0, station_ = -1;
  bool together_ = true, library_ = true, small_ = false, seen_ = false;
  int apart_ = 0;  // how many could not join, when that is what went wrong
  bool starting_ = false, alone_ = false, again_ = false, failed_ = false, held_ = false, fresh_ = false;
  int down_ = -1;  // the row a finger is on
  uint32_t down_at_ = 0, held_at_ = 0, started_at_ = 0, failed_at_ = 0, asked_at_ = 0;
  char started_uri_[sizeof(Station::uri)] = "";
  List left_, right_;
  Key play_, controls_[4];
  lv_obj_t *title_[2]{}, *said_{};
};

void AudioControls::setup() {
  add_tile("rooms", [this]() { return new RoomsTile(this); });
}

void AudioControls::run(const Job &job) {
  job_ = job;
  on_interval(millis());
}

void AudioControls::show_volume(const char *speaker, const char *name, int volume) {
  const std::string who = speaker, words = name;
  tessera::show_popup(this, [this, who, words, volume]() { return new VolumePopup(this, who.c_str(), words.c_str(), volume); });
}

void AudioControls::volume_heard(const char *speaker, int volume) {
  if (popup) popup->heard(speaker, volume);
}

void AudioControls::on_interval(uint32_t now_ms) {
  if (resting_) resting_->rested(now_ms);
  if (job_.step == Job::NONE || static_cast<int32_t>(now_ms - job_.due) < 0) return;
  if (job_.step == Job::JOIN) {
    for (int i = 0; i < job_.count; ++i) {
      if (i && i != job_.first) continue;
      JsonDocument d;
      JsonArray members = d["group_members"].to<JsonArray>();
      for (int k = i + 1; k < (i < job_.first ? job_.first : job_.count); ++k) members.add(std::string(job_.speakers[k]));
      join(job_.speakers[i], d);
    }
    job_.step = Job::PLAY;
    job_.due = now_ms + GROUP_MS;
    return;
  }
  // In a group the first speaker plays for all of them; apart, each gets the station.
  job_.step = Job::NONE;
  for (int i = 0; i < job_.count; ++i)
    if (!job_.together || !i || i == job_.first) play(job_.speakers[i], job_.uri);
}

bool AudioControls::ask_library(RoomsTile *tile, const char *speaker) {
  JsonDocument d;
  d["ask"] = "call_service:media_player.browse_media";
  d["data"]["entity_id"] = speaker;
  d["data"]["media_content_type"] = "music";
  d["data"]["media_content_id"] = "radio";
  const uint32_t id = tessera::send(this, d.as<JsonObjectConst>());
  if (!id) return false;
  forget(tile);
  Ask *free = &asks_[0];
  for (Ask &a : asks_)
    if (!a.tile) free = &a;
  *free = {tile, id};
  return true;
}

void AudioControls::forget(RoomsTile *tile) {
  for (Ask &a : asks_)
    if (a.tile == tile) a = {};
}

void AudioControls::on_message(JsonObjectConst message) {
  const uint32_t id = message["re"] | 0u;
  for (Ask &a : asks_) {
    if (!a.tile || a.id != id) continue;
    RoomsTile *tile = a.tile;
    a = {};
    // A speaker that is not Music Assistant's has no such list: then the picked stations are all there are.
    if (message["ok"] | false) tile->on_library(message["result"]);
    return;
  }
}

}  // namespace esphome::audio_controls
