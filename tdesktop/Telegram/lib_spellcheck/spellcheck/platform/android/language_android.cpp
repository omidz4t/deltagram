// This file is part of Desktop App Toolkit,
// a set of libraries for developing nice desktop applications.
//
// For license and copyright information please follow this link:
// https://github.com/desktop-app/legal/blob/master/LEGAL
//
#include "spellcheck/platform/platform_language.h"

namespace Platform::Language {

LanguageId Recognize(QStringView) {
	// Android's keyboard language is not necessarily the language being typed.
	return {};
}

} // namespace Platform::Language
