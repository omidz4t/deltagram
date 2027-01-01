/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include <QtCore/QCoreApplication>
#include <QtCore/QJniArray>
#include <QtCore/QJniObject>

#include <cstring>
#include <memory>
#include <signal.h>

// The transport uses libfido2's public structures and its existing HID
// descriptor parsers. Keep the vendor library's C-only types private.
#undef _FIDO_INTERNAL
#include <fido.h>

extern "C" int fido_hid_get_usage(const uint8_t *, size_t, uint32_t *);
extern "C" int fido_hid_get_report_len(
	const uint8_t *, size_t, size_t *, size_t *);

namespace {

constexpr auto kUsbClass = "org/deltagram/android/SecurityKeyUsb";
constexpr auto kFidoUsagePage = uint32_t(0xf1d0);

struct UsbHandle {
	QJniObject connection;
	size_t inputLength = 0;
	size_t outputLength = 0;

	~UsbHandle() {
		if (connection.isValid()) {
			connection.callMethod<void>("close");
		}
	}
};

QJniObject UsbContext() {
	return QNativeInterface::QAndroidApplication::context();
}

} // namespace

extern "C" void *fido_hid_open(const char *path) {
	const auto context = UsbContext();
	if (!context.isValid()) {
		return nullptr;
	}
	auto handle = std::make_unique<UsbHandle>();
	handle->connection = QJniObject::callStaticObjectMethod(
		kUsbClass,
		"open",
		"(Landroid/content/Context;Ljava/lang/String;)Lorg/deltagram/android/SecurityKeyUsb;",
		context.object(),
		QJniObject::fromString(QString::fromUtf8(path)).object());
	if (!handle->connection.isValid()) {
		return nullptr;
	}
	const auto report = handle->connection.callMethod<QJniArray<jbyte>>(
		"reportDescriptor").toContainer<QByteArray>();
	const auto bytes = reinterpret_cast<const uint8_t *>(report.constData());
	auto usage = uint32_t(0);
	if (report.isEmpty()
		|| fido_hid_get_usage(bytes, report.size(), &usage) < 0
		|| usage != kFidoUsagePage
		|| fido_hid_get_report_len(
			bytes,
			report.size(),
			&handle->inputLength,
			&handle->outputLength) < 0) {
		return nullptr;
	}
	return handle.release();
}

extern "C" void fido_hid_close(void *opaque) {
	delete static_cast<UsbHandle *>(opaque);
}

extern "C" int fido_hid_read(
		void *opaque,
		unsigned char *buffer,
		size_t length,
		int timeout) {
	const auto handle = static_cast<UsbHandle *>(opaque);
	if (length != handle->inputLength) {
		return -1;
	}
	const auto report = handle->connection.callMethod<QJniArray<jbyte>>(
		"read",
		jint(length),
		jint(timeout)).toContainer<QByteArray>();
	if (size_t(report.size()) != length) {
		return -1;
	}
	std::memcpy(buffer, report.constData(), length);
	return int(length);
}

extern "C" int fido_hid_write(
		void *opaque,
		const unsigned char *buffer,
		size_t length) {
	const auto handle = static_cast<UsbHandle *>(opaque);
	if (length != handle->outputLength + 1 || buffer[0] != 0) {
		return -1;
	}
	// libfido2 prefixes the payload with a report ID for hidraw. The
	// Android transport sends the unnumbered report bytes directly.
	const auto payload = QByteArray::fromRawData(
		reinterpret_cast<const char *>(buffer + 1),
		qsizetype(length - 1));
	const auto written = handle->connection.callMethod<jint>("write", payload);
	return (written == payload.size()) ? int(length) : -1;
}

extern "C" size_t fido_hid_report_in_len(void *opaque) {
	return static_cast<UsbHandle *>(opaque)->inputLength;
}

extern "C" size_t fido_hid_report_out_len(void *opaque) {
	return static_cast<UsbHandle *>(opaque)->outputLength;
}

extern "C" int fido_hid_set_sigmask(void *, const fido_sigset_t *) {
	return FIDO_ERR_INVALID_ARGUMENT;
}

extern "C" int fido_hid_manifest(
		fido_dev_info_t *devices,
		size_t capacity,
		size_t *count) {
	*count = 0;
	if (!capacity) {
		return FIDO_OK;
	}
	if (!devices) {
		return FIDO_ERR_INVALID_ARGUMENT;
	}
	const auto context = UsbContext();
	if (!context.isValid()) {
		return FIDO_OK;
	}
	const auto paths = QJniObject::callStaticObjectMethod(
		kUsbClass,
		"candidates",
		"(Landroid/content/Context;)[Ljava/lang/String;",
		context.object());
	const auto values = QJniArray<jstring>(paths.object<jobjectArray>())
		.toContainer<QStringList>();
	const auto io = fido_dev_io_t{
		fido_hid_open,
		fido_hid_close,
		fido_hid_read,
		fido_hid_write,
	};
	for (const auto &path : values) {
		const auto utf8 = path.toUtf8();
		const auto result = fido_dev_info_set(
			devices, *count, utf8.constData(), "", "", &io, nullptr);
		if (result != FIDO_OK) {
			return result;
		}
		if (++*count == capacity) {
			break;
		}
	}
	return FIDO_OK;
}
