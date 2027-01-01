/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "webauthn/cable_scanner.h"

#include "webauthn/cable_core.h"

#include <QtBluetooth/QBluetoothDeviceDiscoveryAgent>
#include <QtBluetooth/QBluetoothDeviceInfo>
#include <QtBluetooth/QBluetoothUuid>
#include <QtCore/QCoreApplication>
#include <QtCore/QPermissions>
#include <QtCore/QSet>

#include <utility>

namespace Platform::WebAuthn::Cable {
namespace {

class AndroidBleScanner final : public BleScanner {
public:
	~AndroidBleScanner() override {
		stop();
	}

	bool start(
			std::function<void(QByteArray)> onAdvert,
			std::function<void(bool)> onAvailability) override {
		stop();
		if (!(QBluetoothDeviceDiscoveryAgent::supportedDiscoveryMethods()
				& QBluetoothDeviceDiscoveryAgent::LowEnergyMethod)) {
			return false;
		}
		_onAdvert = std::move(onAdvert);
		_onAvailability = std::move(onAvailability);
		_agent = std::make_unique<QBluetoothDeviceDiscoveryAgent>();
		_agent->setLowEnergyDiscoveryTimeout(0);
		QObject::connect(
			_agent.get(),
			&QBluetoothDeviceDiscoveryAgent::deviceDiscovered,
			_agent.get(),
			[this](const QBluetoothDeviceInfo &info) { handleDevice(info); });
		QObject::connect(
			_agent.get(),
			&QBluetoothDeviceDiscoveryAgent::deviceUpdated,
			_agent.get(),
			[this](const QBluetoothDeviceInfo &info) { handleDevice(info); });
		QObject::connect(
			_agent.get(),
			&QBluetoothDeviceDiscoveryAgent::errorOccurred,
			_agent.get(),
			[this] { notifyAvailability(false); });

		auto permission = QBluetoothPermission();
		permission.setCommunicationModes(QBluetoothPermission::Access);
		const auto status = qApp->checkPermission(permission);
		if (status == Qt::PermissionStatus::Undetermined) {
			qApp->requestPermission(
				permission,
				_agent.get(),
				[this](const QPermission &result) {
					if (result.status() == Qt::PermissionStatus::Granted) {
						startDiscovery();
					} else {
						notifyAvailability(false);
					}
				});
		} else if (status == Qt::PermissionStatus::Granted) {
			startDiscovery();
		} else {
			stop();
			return false;
		}
		return true;
	}

	void stop() override {
		_onAdvert = nullptr;
		_onAvailability = nullptr;
		if (_agent) {
			_agent->stop();
			_agent.reset();
		}
		_seen.clear();
	}

private:
	void startDiscovery() {
		_agent->start(QBluetoothDeviceDiscoveryAgent::LowEnergyMethod);
		notifyAvailability(_agent->isActive());
	}

	void notifyAvailability(bool available) {
		const auto callback = std::exchange(_onAvailability, {});
		if (callback) {
			callback(available);
		}
	}

	void handleDevice(const QBluetoothDeviceInfo &info) {
		const auto serviceData = info.serviceData();
		for (const auto id : { quint16(0xfde2), quint16(0xfff9) }) {
			for (const auto &data : serviceData.values(QBluetoothUuid(id))) {
				if (data.size() >= kAdvertSize && !_seen.contains(data)) {
					_seen.insert(data);
					if (_onAdvert) {
						_onAdvert(data);
					}
				}
			}
		}
	}

	std::unique_ptr<QBluetoothDeviceDiscoveryAgent> _agent;
	std::function<void(QByteArray)> _onAdvert;
	std::function<void(bool)> _onAvailability;
	QSet<QByteArray> _seen;
};

} // namespace

std::unique_ptr<BleScanner> MakeBleScanner() {
	return std::make_unique<AndroidBleScanner>();
}

} // namespace Platform::WebAuthn::Cable
