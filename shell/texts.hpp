#pragma once
// Our own words in Windows, where it has none itself: a file for each language in texts/. The kernel uses them, too, for the
// menus of files (kernel/src/registry.cpp).

enum class Text {
#define TEXT_(id, text) id,
#include "texts/en.inc"
#undef TEXT_
};

#define TEXT_(id, text) case Text::id: return text;
// `lcid` is the number of Windows' language; English where we have no words in it.
inline const char16_t *text_in(unsigned lcid, Text t) {
    if (lcid == 0x404 || lcid == 0xC04 || lcid == 0x1404) switch (t) {
#include "texts/zh-Hant.inc"
    }
    switch (lcid & 0x3FF) {
    case 0x01: switch (t) {
#include "texts/ar.inc"
    } break;
    case 0x05: switch (t) {
#include "texts/cs.inc"
    } break;
    case 0x07: switch (t) {
#include "texts/de.inc"
    } break;
    case 0x0A: switch (t) {
#include "texts/es.inc"
    } break;
    case 0x0C: switch (t) {
#include "texts/fr.inc"
    } break;
    case 0x10: switch (t) {
#include "texts/it.inc"
    } break;
    case 0x11: switch (t) {
#include "texts/ja.inc"
    } break;
    case 0x12: switch (t) {
#include "texts/ko.inc"
    } break;
    case 0x13: switch (t) {
#include "texts/nl.inc"
    } break;
    case 0x15: switch (t) {
#include "texts/pl.inc"
    } break;
    case 0x16: switch (t) {
#include "texts/pt.inc"
    } break;
    case 0x18: switch (t) {
#include "texts/ro.inc"
    } break;
    case 0x19: switch (t) {
#include "texts/ru.inc"
    } break;
    case 0x1E: switch (t) {
#include "texts/th.inc"
    } break;
    case 0x1F: switch (t) {
#include "texts/tr.inc"
    } break;
    case 0x22: switch (t) {
#include "texts/uk.inc"
    } break;
    case 0x04: switch (t) {
#include "texts/zh-Hans.inc"
    } break;
    }
    switch (t) {
#include "texts/en.inc"
    }
    return u"";
}
#undef TEXT_

#ifdef _WIN32
inline const wchar_t *text_of(Text t) { return reinterpret_cast<const wchar_t *>(text_in(GetUserDefaultUILanguage(), t)); }
// The languages Windows writes from the right: Arabic, Hebrew, and the others of that script.
constexpr bool from_right(unsigned language) {
    switch (language & 0x3FF) {
        case 0x01:  // Arabic
        case 0x0D:  // Hebrew
        case 0x20:  // Urdu
        case 0x29:  // Persian
        case 0x2D:  // Divehi
        case 0x3D:  // Yiddish
        case 0x59:  // Sindhi
        case 0x5A:  // Syriac (0x0A is Spanish)
        case 0x60:  // Kashmiri
        case 0x63:  // Pashto
        case 0x80:  // Uighur
        case 0x92:  // Central Kurdish
            return true;
        default:
            return false;
    }
}
static_assert(from_right(0x0401) && from_right(0x040D) && from_right(0x045A) && from_right(0x0429));  // Arabic, Hebrew, Syriac, Persian
static_assert(!from_right(0x0C0A) && !from_right(0x080A) && !from_right(0x0409) && !from_right(0x0416));  // Spanish (two), English, Portuguese
inline bool right_to_left() { return from_right(GetUserDefaultUILanguage()); }
#endif
