/**
 * @file    text_strip.h
 * @brief   Running text: turns a UTF-8 text into a strip of columns.
 *
 * Letters are capitals 7 points high with 3 more rows for the accents. Knows
 * Czech and Slovak (and the common Western) letters, digits, punctuation, the
 * degree sign and a heart; anything else becomes '?'.
 */
#pragma once

#include <stdint.h>
#include <stddef.h>
#include "config.h"

namespace TextStrip {

  constexpr uint8_t  ROWS     = 10;                // bit 0 = top row
  constexpr uint16_t COLS_MAX = TEXT_MAX_CHARS * 6;

  /// Fills cols (COLS_MAX entries), returns the width of the text in points.
  uint16_t build(const char* utf8, uint16_t* cols);

}  // namespace TextStrip
