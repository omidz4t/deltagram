#pragma once

#include <QByteArray>
#include <QImage>
#include <QColor>

namespace Delta {

// The file of an avatar as it is now, empty if it can't be read.
[[nodiscard]] QByteArray AvatarContent(quint64 photoId);
[[nodiscard]] QImage AvatarImage(const QByteArray &content);
[[nodiscard]] QImage AvatarImage(quint64 photoId);
[[nodiscard]] QColor SelfAvatarColor();

} // namespace Delta
