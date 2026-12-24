/**
 * @file    motifs.h
 * @brief   Christmas motif library (built in) and the user's own motifs
 *          (drawn in the web editor or a running text, stored in flash).
 *
 * Every motif has a number (id):
 *   0 .. builtinCount()-1          built-in motifs (pixel art in motifs.cpp,
 *                                   the last one is "PF <year>")
 *   USER_BASE .. USER_BASE+15       user motifs, one NVS blob each
 *
 * All functions are called from the Arduino loop task only (web server and
 * Station run there), so no locking is needed.
 */
#pragma once

#include <stdint.h>
#include <time.h>
#include <ArduinoJson.h>
#include "frame.h"

namespace Motifs {

  constexpr uint8_t  USER_MAX  = 16;
  constexpr uint16_t USER_BASE = 100;
  constexpr uint8_t  MOTIF_NAME_LEN  = 24;     // bytes incl. '\0' (UTF-8)

  /// Read the names of the stored user motifs. Call once in setup().
  void begin();

  uint8_t builtinCount();
  uint8_t userCount();
  bool    isUser(uint16_t id);
  bool    exists(uint16_t id);

  /// Draw a motif. local = current time (for "PF <year>"), may be nullptr.
  /// Returns false when the motif does not exist (frame is then cleared).
  bool render(uint16_t id, Frame& f, const struct tm* local);

  /// Name of a motif (built-in: Czech or English by lang).
  bool name(uint16_t id, uint8_t lang, char* out, size_t cap);

  /// Save a user motif. id = existing user id to overwrite, or -1 for a new
  /// one. Returns the id, -1 when all USER_MAX slots are taken, -2 on a flash
  /// error.
  int save(int id, const char* name, const Frame& f);

  /// The same for a running text (colour as in frame.h).
  int saveText(int id, const char* text, uint8_t color);

  /// Is the motif a running text? render() draws only its beginning.
  bool isText(uint16_t id);
  constexpr size_t TEXT_BYTES = TEXT_MAX_CHARS * 2 + 8;     // UTF-8 incl. '\0'
  bool text(uint16_t id, char* out, size_t cap, uint8_t* color);

  /// Delete a user motif (built-in ones cannot be deleted).
  bool remove(uint16_t id);

  /// Which motifs the playback goes through: bit per built-in id / user slot.
  struct Selection { uint32_t builtin; uint16_t user; };
  bool selected(uint16_t id, const Selection& sel);
  void select(uint16_t id, bool on, Selection& sel);

  /// The next existing selected motif after id (built-in first, then user),
  /// wraps. Returns fallback when nothing is selected.
  uint16_t next(uint16_t id, const Selection& sel, uint16_t fallback);

  /// +1 after every save / delete – lets the station redraw an edited motif.
  uint32_t version();

  /// Position of a motif in the table of effects (Settings motifFx):
  /// built-in 0..31, own 32..47.
  uint8_t fxIndex(uint16_t id);

  /// {builtin:[{id,name,on,fx,speed}], user:[…], userMax}; on = selected,
  /// fx = effect number (effects.h), speed 0..2, text:true = running text
  void listJson(JsonObject out, uint8_t lang, const Selection& sel, const uint8_t* fx);

}  // namespace Motifs
