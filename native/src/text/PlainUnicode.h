#pragma once

#include <include/core/SkRefCnt.h>

class SkUnicode;

namespace xgu::text {

// `icu`, with a short way for the text most of a game consists of: numbers, names and
// labels in Latin, Greek or Cyrillic letters, printable ASCII around them. ICU makes a
// line and a character iterator and a bidi object for every text, however short, and
// that took a fifth of the time a short text needs to be shaped. The answers are the
// same.
sk_sp<SkUnicode> withPlainTextFastPath(sk_sp<SkUnicode> icu);

} // namespace xgu::text
