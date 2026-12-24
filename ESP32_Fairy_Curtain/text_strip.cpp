/**
 * @file    text_strip.cpp
 * @brief   Font and text -> columns (see text_strip.h).
 */
#include "text_strip.h"

namespace {

constexpr char CH_DEGREE = '\x01';
constexpr char CH_HEART  = '\x02';

// 7 rows, the lowest bit is the right column of the letter
struct Letter { char ch; uint8_t w; uint8_t rows[7]; };
constexpr Letter FONT[] = {
  {'A', 4, {0b00110, 0b01001, 0b01001, 0b01111, 0b01001, 0b01001, 0b01001}},
  {'B', 4, {0b01110, 0b01001, 0b01001, 0b01110, 0b01001, 0b01001, 0b01110}},
  {'C', 4, {0b00110, 0b01001, 0b01000, 0b01000, 0b01000, 0b01001, 0b00110}},
  {'D', 4, {0b01110, 0b01001, 0b01001, 0b01001, 0b01001, 0b01001, 0b01110}},
  {'E', 4, {0b01111, 0b01000, 0b01000, 0b01110, 0b01000, 0b01000, 0b01111}},
  {'F', 4, {0b01111, 0b01000, 0b01000, 0b01110, 0b01000, 0b01000, 0b01000}},
  {'G', 4, {0b00110, 0b01001, 0b01000, 0b01011, 0b01001, 0b01001, 0b00111}},
  {'H', 4, {0b01001, 0b01001, 0b01001, 0b01111, 0b01001, 0b01001, 0b01001}},
  {'I', 3, {0b00111, 0b00010, 0b00010, 0b00010, 0b00010, 0b00010, 0b00111}},
  {'J', 4, {0b00011, 0b00001, 0b00001, 0b00001, 0b00001, 0b01001, 0b00110}},
  {'K', 4, {0b01001, 0b01001, 0b01010, 0b01100, 0b01010, 0b01001, 0b01001}},
  {'L', 3, {0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b00111}},
  {'M', 5, {0b10001, 0b11011, 0b10101, 0b10101, 0b10001, 0b10001, 0b10001}},
  {'N', 4, {0b01001, 0b01101, 0b01101, 0b01011, 0b01011, 0b01001, 0b01001}},
  {'O', 4, {0b00110, 0b01001, 0b01001, 0b01001, 0b01001, 0b01001, 0b00110}},
  {'P', 4, {0b01110, 0b01001, 0b01001, 0b01110, 0b01000, 0b01000, 0b01000}},
  {'Q', 4, {0b00110, 0b01001, 0b01001, 0b01001, 0b01001, 0b01010, 0b00101}},
  {'R', 4, {0b01110, 0b01001, 0b01001, 0b01110, 0b01010, 0b01001, 0b01001}},
  {'S', 4, {0b00111, 0b01000, 0b01000, 0b00110, 0b00001, 0b00001, 0b01110}},
  {'T', 5, {0b11111, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100}},
  {'U', 4, {0b01001, 0b01001, 0b01001, 0b01001, 0b01001, 0b01001, 0b00110}},
  {'V', 5, {0b10001, 0b10001, 0b10001, 0b10001, 0b01010, 0b01010, 0b00100}},
  {'W', 5, {0b10001, 0b10001, 0b10001, 0b10101, 0b10101, 0b11011, 0b10001}},
  {'X', 5, {0b10001, 0b10001, 0b01010, 0b00100, 0b01010, 0b10001, 0b10001}},
  {'Y', 5, {0b10001, 0b10001, 0b01010, 0b00100, 0b00100, 0b00100, 0b00100}},
  {'Z', 4, {0b01111, 0b00001, 0b00010, 0b00100, 0b01000, 0b01000, 0b01111}},
  {'0', 4, {0b00110, 0b01001, 0b01001, 0b01001, 0b01001, 0b01001, 0b00110}},
  {'1', 3, {0b00010, 0b00110, 0b00010, 0b00010, 0b00010, 0b00010, 0b00111}},
  {'2', 4, {0b00110, 0b01001, 0b00001, 0b00010, 0b00100, 0b01000, 0b01111}},
  {'3', 4, {0b01110, 0b00001, 0b00001, 0b00110, 0b00001, 0b00001, 0b01110}},
  {'4', 4, {0b01001, 0b01001, 0b01001, 0b01111, 0b00001, 0b00001, 0b00001}},
  {'5', 4, {0b01111, 0b01000, 0b01110, 0b00001, 0b00001, 0b01001, 0b00110}},
  {'6', 4, {0b00110, 0b01000, 0b01000, 0b01110, 0b01001, 0b01001, 0b00110}},
  {'7', 4, {0b01111, 0b00001, 0b00010, 0b00010, 0b00100, 0b00100, 0b00100}},
  {'8', 4, {0b00110, 0b01001, 0b01001, 0b00110, 0b01001, 0b01001, 0b00110}},
  {'9', 4, {0b00110, 0b01001, 0b01001, 0b00111, 0b00001, 0b00001, 0b00110}},
  {'.', 1, {0b00000, 0b00000, 0b00000, 0b00000, 0b00000, 0b00000, 0b00001}},
  {',', 2, {0b00000, 0b00000, 0b00000, 0b00000, 0b00000, 0b00001, 0b00010}},
  {':', 1, {0b00000, 0b00000, 0b00001, 0b00000, 0b00001, 0b00000, 0b00000}},
  {';', 2, {0b00000, 0b00000, 0b00001, 0b00000, 0b00000, 0b00001, 0b00010}},
  {'!', 1, {0b00001, 0b00001, 0b00001, 0b00001, 0b00001, 0b00000, 0b00001}},
  {'?', 4, {0b01110, 0b00001, 0b00001, 0b00110, 0b00100, 0b00000, 0b00100}},
  {'-', 3, {0b00000, 0b00000, 0b00000, 0b00111, 0b00000, 0b00000, 0b00000}},
  {'+', 5, {0b00000, 0b00100, 0b00100, 0b11111, 0b00100, 0b00100, 0b00000}},
  {'=', 3, {0b00000, 0b00000, 0b00111, 0b00000, 0b00111, 0b00000, 0b00000}},
  {'/', 4, {0b00001, 0b00001, 0b00010, 0b00010, 0b00100, 0b01000, 0b01000}},
  {'(', 2, {0b00001, 0b00010, 0b00010, 0b00010, 0b00010, 0b00010, 0b00001}},
  {')', 2, {0b00010, 0b00001, 0b00001, 0b00001, 0b00001, 0b00001, 0b00010}},
  {'\'', 1, {0b00001, 0b00001, 0b00000, 0b00000, 0b00000, 0b00000, 0b00000}},
  {'"', 3, {0b00101, 0b00101, 0b00000, 0b00000, 0b00000, 0b00000, 0b00000}},
  {'%', 4, {0b01001, 0b01001, 0b00010, 0b00110, 0b00100, 0b01001, 0b01001}},
  {'*', 5, {0b00000, 0b10101, 0b01110, 0b11111, 0b01110, 0b10101, 0b00000}},
  {'#', 5, {0b00000, 0b01010, 0b11111, 0b01010, 0b11111, 0b01010, 0b00000}},
  {'&', 5, {0b01100, 0b10010, 0b10100, 0b01000, 0b10101, 0b10010, 0b01101}},
  {'@', 5, {0b01110, 0b10001, 0b10111, 0b10101, 0b10111, 0b10000, 0b01110}},
  {'_', 4, {0b00000, 0b00000, 0b00000, 0b00000, 0b00000, 0b00000, 0b01111}},
  {'<', 4, {0b00001, 0b00010, 0b00100, 0b01000, 0b00100, 0b00010, 0b00001}},
  {'>', 4, {0b01000, 0b00100, 0b00010, 0b00001, 0b00010, 0b00100, 0b01000}},
  {CH_DEGREE, 3, {0b00010, 0b00101, 0b00010, 0b00000, 0b00000, 0b00000, 0b00000}},
  {CH_HEART, 5, {0b00000, 0b01010, 0b11111, 0b11111, 0b01110, 0b00100, 0b00000}},
};

enum Accent : uint8_t { NONE, ACUTE, CARON, RING, DOTS, HAT };

struct Mapped { uint16_t cp; char base; Accent accent; };
constexpr Mapped MAPPED[] = {                      // capitals only
  {0x00B0, CH_DEGREE, NONE}, {0x2665, CH_HEART, NONE}, {0x2764, CH_HEART, NONE},
  {0x2013, '-', NONE}, {0x2014, '-', NONE}, {0x2019, '\'', NONE}, {0x201A, ',', NONE},
  {0x2026, '.', NONE}, {0x201C, '"', NONE}, {0x201D, '"', NONE}, {0x201E, '"', NONE},
  {0x00C0, 'A', NONE}, {0x00C1, 'A', ACUTE}, {0x00C2, 'A', HAT}, {0x00C4, 'A', DOTS},
  {0x00C7, 'C', NONE}, {0x00C8, 'E', NONE}, {0x00C9, 'E', ACUTE}, {0x00CA, 'E', HAT}, {0x00CB, 'E', DOTS},
  {0x00CD, 'I', ACUTE}, {0x00CE, 'I', HAT}, {0x00D1, 'N', NONE}, {0x00D3, 'O', ACUTE}, {0x00D4, 'O', HAT},
  {0x00D6, 'O', DOTS}, {0x00DA, 'U', ACUTE}, {0x00DC, 'U', DOTS}, {0x00DD, 'Y', ACUTE},
  {0x0104, 'A', NONE}, {0x0106, 'C', ACUTE}, {0x010C, 'C', CARON}, {0x010E, 'D', CARON},
  {0x0118, 'E', NONE}, {0x011A, 'E', CARON}, {0x0139, 'L', ACUTE}, {0x013D, 'L', CARON}, {0x0141, 'L', NONE},
  {0x0143, 'N', ACUTE}, {0x0147, 'N', CARON}, {0x0154, 'R', ACUTE}, {0x0158, 'R', CARON},
  {0x015A, 'S', ACUTE}, {0x0160, 'S', CARON}, {0x0164, 'T', CARON}, {0x016E, 'U', RING},
  {0x0179, 'Z', ACUTE}, {0x017B, 'Z', DOTS}, {0x017D, 'Z', CARON},
};

uint32_t capital(uint32_t c) {
  if (c >= 'a' && c <= 'z')                       return c - 32;
  if (c >= 0xE0 && c <= 0xFE && c != 0xF7)        return c - 32;
  if (c >= 0x139 && c <= 0x148)                   return c & 1 ? c : c - 1;      // capitals are odd here
  if (c >= 0x179 && c <= 0x17E)                   return c & 1 ? c : c - 1;
  if (c >= 0x100 && c <= 0x177)                   return c & ~1u;
  return c;
}

// Next code point; a broken byte counts as '?'
uint32_t nextChar(const char*& s) {
  const uint8_t a = *s++;
  if (a < 0x80) return a;
  const int more = (a & 0xE0) == 0xC0 ? 1 : (a & 0xF0) == 0xE0 ? 2 : (a & 0xF8) == 0xF0 ? 3 : 0;
  if (!more) return '?';
  uint32_t c = a & (0x3F >> more);
  for (int i = 0; i < more; i++) {
    if ((*s & 0xC0) != 0x80) return '?';
    c = c << 6 | (*s++ & 0x3F);
  }
  return c;
}

const Letter* find(char ch) {
  for (const Letter& l : FONT) if (l.ch == ch) return &l;
  return nullptr;
}

// Rows 0..2 above the letter, w = its width
void addAccent(uint16_t* col, uint8_t w, Accent a) {
  auto dot = [&](int x, int y) { if (x >= 0 && x < w) col[x] |= 1u << y; };
  const int l = w == 4 ? 0 : (w - 3) / 2, r = w == 4 ? 3 : l + 2;      // outer points
  auto middle = [&](int y) { for (int x = l + 1; x < r; x++) dot(x, y); };
  switch (a) {
    case ACUTE: dot(r, 0); dot(r - 1, 1); break;
    case CARON: dot(l, 0); dot(r, 0); middle(1); break;
    case HAT:   middle(0); dot(l, 1); dot(r, 1); break;
    case DOTS:  dot(l, 1); dot(r, 1); break;
    case RING:  middle(0); dot(l, 1); dot(r, 1); middle(2); break;
    default: break;
  }
}

}  // namespace

namespace TextStrip {

uint16_t build(const char* s, uint16_t* cols) {
  uint16_t w = 0;
  while (*s) {
    uint32_t cp = nextChar(s);
    if (cp == 0xFE0F || cp == 0x200D) continue;    // invisible parts of an emoji
    cp = capital(cp);
    if (cp == ' ' || cp == 0xA0 || cp < ' ') {
      if (w + 3 > COLS_MAX) break;
      for (int i = 0; i < 3; i++) cols[w++] = 0;
      continue;
    }
    char   base   = cp < 0x80 ? (char)cp : '?';
    Accent accent = NONE;
    for (const Mapped& m : MAPPED) if (m.cp == cp) { base = m.base; accent = m.accent; break; }
    const Letter* l = find(base);
    if (!l) l = find('?');
    if (w + l->w + 1 > COLS_MAX) break;
    for (uint8_t x = 0; x < l->w; x++) {
      cols[w + x] = 0;
      for (uint8_t y = 0; y < 7; y++)
        if (l->rows[y] >> (l->w - 1 - x) & 1) cols[w + x] |= 1u << (y + 3);
    }
    addAccent(cols + w, l->w, accent);
    w += l->w;
    cols[w++] = 0;                                 // gap
  }
  return w;
}

}  // namespace TextStrip
