/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "platform/platform_current_geo_location.h"

#include "core/current_geo_location.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QPermissions>
#include <QtPositioning/QGeoPositionInfoSource>

namespace Platform {
namespace {

void RequestLocation(Fn<void(Core::GeoLocation)> callback) {
	auto source = QGeoPositionInfoSource::createDefaultSource(qApp);
	if (!source) {
		callback({});
		return;
	}
	auto done = std::make_shared<Fn<void(Core::GeoLocation)>>(std::move(callback));
	const auto finish = [=](Core::GeoLocation location) {
		if (*done) {
			auto invoke = std::exchange(*done, {});
			source->deleteLater();
			invoke(location);
		}
	};
	QObject::connect(source, &QGeoPositionInfoSource::positionUpdated, source,
		[=](const QGeoPositionInfo &info) {
			const auto coordinate = info.coordinate();
			finish(coordinate.isValid() ? Core::GeoLocation{
				.point = QPointF(coordinate.latitude(), coordinate.longitude()),
				.accuracy = Core::GeoLocationAccuracy::Exact,
			} : Core::GeoLocation());
		});
	QObject::connect(source, &QGeoPositionInfoSource::errorOccurred, source,
		[=](QGeoPositionInfoSource::Error) { finish({}); });
	source->requestUpdate(10000);
}

} // namespace

void ResolveCurrentExactLocation(Fn<void(Core::GeoLocation)> callback) {
	auto permission = QLocationPermission();
	permission.setAccuracy(QLocationPermission::Precise);
	permission.setAvailability(QLocationPermission::WhenInUse);
	const auto status = qApp->checkPermission(permission);
	if (status == Qt::PermissionStatus::Granted) {
		RequestLocation(std::move(callback));
	} else if (status == Qt::PermissionStatus::Undetermined) {
		qApp->requestPermission(permission, qApp,
			[callback = std::move(callback)](const QPermission &result) mutable {
				if (result.status() == Qt::PermissionStatus::Granted) {
					RequestLocation(std::move(callback));
				} else {
					callback({});
				}
			});
	} else {
		callback({});
	}
}

void ResolveLocationAddress(
		const Core::GeoLocation &,
		const QString &,
		Fn<void(Core::GeoAddress)> callback) {
	// Leave reverse lookup to the shared provider selected by Core.
	callback({});
}

} // namespace Platform
