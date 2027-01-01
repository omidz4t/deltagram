/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "core/launcher.h"

namespace Platform {

class Launcher final : public Core::Launcher {
public:
	using Core::Launcher::Launcher;

private:
	bool launchUpdater(UpdaterLaunch action) override {
		// Android updates the installed package through the package manager.
		return false;
	}
};

} // namespace Platform
