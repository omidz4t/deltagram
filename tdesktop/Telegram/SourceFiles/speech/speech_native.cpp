/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "speech/speech_native.h"

namespace Speech {

int32 LibraryVersion() {
	return 0;
}

LoadedModels LoadRecognizer(const QByteArray &, const QByteArray &) {
	return { .error = LoadError::Model };
}

LoadedModels LoadLanguageIdentifier(const QByteArray &) {
	return { .error = LoadError::Model };
}

std::vector<QString> LanguageLabels(const TinylidModel *) {
	return {};
}

std::vector<float> IdentifyLanguage(
		const TinylidModel *,
		gsl::span<const float>,
		const QByteArray &) {
	return {};
}

RecognitionSession::RecognitionSession(
	std::shared_ptr<const tinyasr_models> models,
	const QByteArray &)
: _models(std::move(models)) {
}

RecognitionSession::~RecognitionSession() = default;

bool RecognitionSession::valid() const {
	return false;
}

QByteArray RecognitionSession::push(gsl::span<const float>) {
	return {};
}

QByteArray RecognitionSession::finish() {
	return {};
}

RecognitionFile::RecognitionFile(
	std::shared_ptr<const tinyasr_models> models,
	gsl::span<const float>,
	const QByteArray &)
: _models(std::move(models)) {
}

RecognitionFile::~RecognitionFile() = default;

bool RecognitionFile::valid() const {
	return false;
}

QString RecognitionFile::language() const {
	return {};
}

QByteArray RecognitionFile::next() {
	return {};
}

} // namespace Speech
