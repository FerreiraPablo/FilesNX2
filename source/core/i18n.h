#pragma once
#include "core.h"

namespace fx {

// Centralized UI translations. Keys are the English source strings;
// tr() returns the current language's text (falling back to English).
// trf() is the printf variant for formatted strings (key = English format).
enum Lang { LangEn = 0, LangEs = 1, LangFr = 2, LangPt = 3 };
inline constexpr int kLangCount = 4;

void setLanguage(int lang);
int currentLanguage();

const char* tr(const char* en);
string trf(const char* enFormat, ...);

} // namespace fx
