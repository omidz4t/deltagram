#pragma once

#include "base/basic_types.h"
#include "rpl/producer.h"

#include <QImage>

namespace Delta {

[[nodiscard]] rpl::producer<bool> ProfilePausedValue(int accountId);
void ToggleProfilePaused(int accountId, Fn<void(QString error)> done);

[[nodiscard]] inline QString ProfilePowerLabel(bool paused) {
	return paused
		? QStringLiteral("Turn On Profile")
		: QStringLiteral("Turn Off Profile");
}

[[nodiscard]] inline QImage GrayProfileAvatar(const QImage &avatar) {
	auto gray = avatar.convertToFormat(QImage::Format_ARGB32);
	for (auto y = 0; y != gray.height(); ++y) {
		const auto pixels = reinterpret_cast<QRgb*>(gray.scanLine(y));
		for (auto x = 0; x != gray.width(); ++x) {
			const auto lightness = qGray(pixels[x]);
			pixels[x] = qRgba(lightness, lightness, lightness, qAlpha(pixels[x]));
		}
	}
	return gray;
}

} // namespace Delta
