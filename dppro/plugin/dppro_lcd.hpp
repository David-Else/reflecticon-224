// The DP Pro's 2 x 24 character LCD as dots, for the kit's Pixels element (dppro_panel.hpp).
//
// The module is an HD44780-type character LCD: the panel link's commands are that controller's (core/panel.hpp), and
// the OS uses $7E and $7F as arrows, which places its character set as ROM code A00, drawn by the kit
// (shared/core/hd44780.hpp). OS 1.10 defines no glyphs of its own (no $93 command in its code), and
// core/panel.hpp keeps codes below $20 as '#', so nothing else reaches the glass.
#pragma once
#include "../../shared/core/hd44780.hpp"
#include <cstdint>

namespace dpproplug {

// The glass in dot pitches: 24 cells of 5 x 8 dots with a dot's pitch between cells, the two lines 10 dots apart,
// and a margin round them. From photographs of a unit: the character pitch 3.61 mm, the line pitch 7.1 mm, the
// glass 91.5 x 15.5 mm.
constexpr int kLcdDotsW = 152, kLcdDotsH = 22, kLcdCol0 = 4, kLcdRow0 = 3, kLcdCell = 6, kLcdLine = 10;
constexpr float kLcdPitchX = 3.61f / 6.0f, kLcdPitchY = 0.71f;
constexpr kit::hd44780::Glass kLcdGlass{24, 2, kLcdCol0, kLcdRow0, kLcdLine, kLcdDotsW, kLcdDotsH};

// The 48 characters (line 1, then line 2) as dots: kLcdDotsW x kLcdDotsH, row by row from the top-left, 1 = lit.
inline void lcd_dots(const char* text, uint8_t* dots) {
    uint8_t codes[48];
    for (int i = 0; i < 48; i++) codes[i] = static_cast<uint8_t>(text[i]);
    kit::hd44780::draw(kLcdGlass, codes, nullptr, -1, dots);
}

}  // namespace dpproplug
