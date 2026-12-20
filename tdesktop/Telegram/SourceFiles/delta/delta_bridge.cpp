/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#include "delta/core_accounts_path.h"
#include "delta/delta_bridge.h"
#include "delta/delta_calls.h"
#include "delta/delta_theme.h"
#include "delta/delta_webxdc.h"
#include "delta/webxdc_storage.h"
#include "delta/compose_queue_sender.h"
#include "delta/profile_activity.h"
#include "delta/profile_pause.h"
#include "delta/chat_mute.h"
#include "delta/chat_list_summary.h"
#include "delta/incoming_notification.h"
#include "delta/send_permission.h"
#include "delta/contact_request_actions.h"
#include "delta/open_contact_chat.h"
#include "delta/group_info.h"
#include "delta/search_chat_metadata.h"
#include "delta/full_message.h"

#include "apiwrap.h"
#include "api/api_common.h"
#include "api/api_editing.h"
#include "delta/account_scope.h"
#include "delta/backup_transfer.h"
#include "delta/backup_export.h"
#include "delta/message_order.h"
#include "delta/history_sync.h"
#include "delta/message_visibility.h"
#include "delta/message_download.h"
#include "delta/message_capabilities.h"
#include "delta/message_changes.h"
#include "delta/media_identity.h"
#include "delta/photo_cache.h"
#include "delta/avatar_image.h"

#include "base/weak_ptr.h"
#include "core/application.h"
#include "core/file_location.h"
#include "data/components/recent_peers.h"
#include "data/components/top_peers.h"
#include "data/data_document.h"
#include "data/data_drafts.h"
#include "data/data_changes.h"
#include "data/data_folder.h"
#include "data/data_histories.h"
#include "data/data_photo.h"
#include "data/data_photo_media.h"
#include "data/data_peer.h"
#include "data/data_peer_id.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "data/notify/data_notify_settings.h"
#include "dialogs/dialogs_main_list.h"
#include "dialogs/dialogs_row.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_components.h"
#include "history/history_item_helpers.h"
#include "main/backend_session_identity.h"
#include "main/backend_startup.h"
#include "main/main_account.h"
#include "main/main_session.h"
#include "main/main_session_settings.h"
#include "media/player/media_player_instance.h"
#include "mtproto/details/mtproto_serialized_request.h"
#include "mtproto/mtp_instance.h"
#include "mtproto/mtproto_response.h"
#include "rpl/variable.h"
#include "storage/storage_account.h"
#include "storage/storage_facade.h"
#include "storage/storage_shared_media.h"
#include "storage/file_upload.h"
#include "ui/image/image_location.h"
#include "ui/image/image_prepare.h"
#include "window/window_session_controller.h"
#include "window/notifications_manager.h"

#include <QApplication>
#include <QBuffer>
#include <QDateTime>
#include <QJsonArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QStandardPaths>
#include <QTimer>
#include <QTemporaryFile>

#include <algorithm>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <utility>

namespace Delta {

class PreparedSend final {
public:
	~PreparedSend() { if (released) released(); }
	int account = 0;
	int chat = 0;
	int epoch = 0;
	bool owned = false;
	bool finished = false;
	ComposeDraft saved;
	Fn<void()> released;
};

namespace {

constexpr int kSelfUserId = int(Main::kCoreSessionSelfBare);
static_assert(kSelfUserId == 1'000'000);
// About 19 photos of 1280x960, or 4 at the 2560 px side limit.
constexpr auto kPhotoCacheLimit = qint64(96) * 1024 * 1024;
[[nodiscard]] qint64 MessageMediaId(int messageId);

[[nodiscard]] bool HasError(const QJsonObject &reply) {
	return reply.contains(u"error"_q);
}

[[nodiscard]] QString ErrorText(const QJsonObject &reply) {
	const auto error = reply.value(u"error"_q);
	if (error.isObject()) {
		const auto message = error.toObject().value(u"message"_q).toString();
		if (!message.isEmpty()) {
			return message;
		}
	}
	return u"Request failed."_q;
}

[[nodiscard]] std::optional<QJsonObject> SearchHitMessage(
		const QJsonObject &reply,
		int msgId) {
	if (HasError(reply) || msgId <= 0) {
		return std::nullopt;
	}
	const auto result = reply.value(u"result"_q);
	if (!result.isObject()) {
		return std::nullopt;
	}
	const auto data = result.toObject();
	const auto id = data.value(u"id"_q);
	const auto chat = data.value(u"chatId"_q);
	const auto chatId = chat.toInt();
	if (!id.isDouble()
		|| id.toInt() != msgId
		|| id.toDouble() != double(msgId)
		|| !chat.isDouble()
		|| chat.toDouble() != double(chatId)
		|| !CoreSearchChatId(chatId)) {
		return std::nullopt;
	}
	return data;
}

QHash<qint64, QString> AvatarFiles;
QHash<qint64, QByteArray> AvatarPng;

struct PeerSubtitle {
	qint64 lastSeen = 0;
	QString line;
};

QHash<uint64, PeerSubtitle> PeerSubtitles;
QHash<uint64, int> GroupMemberCounts;
QHash<uint64, QJsonObject> ChannelInfos;
QHash<int, int> ChannelViews;
QHash<int, QJsonObject> SharedContacts;
QSet<uint64> GroupChats;
QSet<uint64> DirectChats;
QHash<uint64, CoreChatType> CoreChatTypes;
QHash<uint64, ContactRow> SenderContacts;
rpl::variable<int> ChannelRevision = 0;
rpl::variable<int> AccountViewRevision = 0;
rpl::variable<int> ComposerRevision = 0;
rpl::variable<int> ProfileActivityRevision = 0;

void RememberSubtitle(int userId, qint64 lastSeen, const QString &line) {
	auto &slot = PeerSubtitles[userId];
	slot.lastSeen = lastSeen;
	slot.line = line;
}

[[nodiscard]] MTPUserProfilePhoto MakeProfilePhoto(const QString &path) {
	if (path.isEmpty() || !QFileInfo::exists(path)) {
		return MTP_userProfilePhotoEmpty();
	}
	const auto info = QFileInfo(path);
	const auto photoId = qint64(
		(uint64(qHash(
			path + QString::number(info.lastModified().toMSecsSinceEpoch())
				+ QString::number(info.size()))) & 0x7FFFFFFFFFFFFFFEULL) + 1);
	AvatarFiles.insert(photoId, path);
	return MTP_userProfilePhoto(
		MTP_flags(0),
		MTP_long(photoId),
		MTPbytes(),
		MTP_int(2));
}

[[nodiscard]] MTPUser MakeUser(
		uint64 id,
		const QString &name,
		bool self,
		const QString &avatar = QString()) {
	auto flags = MTPDuser::Flags(MTPDuser::Flag::f_first_name);
	if (self) {
		flags |= MTPDuser::Flag::f_self;
	} else {
		flags |= MTPDuser::Flag::f_contact;
	}
	const auto photo = MakeProfilePhoto(avatar);
	if (photo.type() == mtpc_userProfilePhoto) {
		flags |= MTPDuser::Flag::f_photo;
	}
	const auto known = CoreIdFitsInt(id)
		? PeerSubtitles.constFind(int(id))
		: PeerSubtitles.cend();
	const auto lastSeen = (!self && known != PeerSubtitles.cend())
		? known->lastSeen
		: qint64(0);
	if (lastSeen > 0) {
		flags |= MTPDuser::Flag::f_status;
	}
	const auto wasOnline = int(std::min(
		lastSeen,
		qint64(std::numeric_limits<int>::max())));
	return MTP_user(
		MTP_flags(flags),
		MTP_long(id),
		MTPlong(), // access_hash
		MTP_string(name.isEmpty() ? u"Unknown"_q : name),
		MTPstring(), // last_name
		MTPstring(), // username
		MTPstring(), // phone
		photo,
		(lastSeen > 0)
			? MTP_userStatusOffline(MTP_int(wasOnline))
			: MTPUserStatus(),
		MTPint(), // bot_info_version
		MTPVector<MTPRestrictionReason>(),
		MTPstring(), // bot_inline_placeholder
		MTPstring(), // lang_code
		MTPEmojiStatus(),
		MTPVector<MTPUsername>(),
		MTPRecentStory(),
		MTPPeerColor(), // color
		MTPPeerColor(), // profile_color
		MTPint(), // bot_active_users
		MTPlong(), // bot_verification_icon
		MTPlong(), // send_paid_messages_stars
		MTPlong()); // linked_community_id
}

QHash<qint64, QString> PhotoFiles;
PhotoCache PhotoImages(kPhotoCacheLimit);
QHash<qint64, QString> DocumentFiles;
QHash<int, QJsonObject> CoreMessages;
QHash<int, int> CoreReadReceipts;
QHash<int, int> CoreSummaryStatuses;
QHash<int, QJsonObject> WebxdcInfos;
QHash<int, QString> WebxdcIcons;
QSet<int> WebxdcFetching;
QSet<int> WebxdcIconFetching;
std::map<int, std::set<FullMsgId>> WebxdcIconWaiters;

[[nodiscard]] bool IsWebxdcInfo(const QJsonObject &data) {
	return data.value(u"systemMessageType"_q).toString() == u"WebxdcInfoMessage"_q;
}

[[nodiscard]] int WebxdcInfoParent(const QJsonObject &data) {
	return IsWebxdcInfo(data) ? data.value(u"parentId"_q).toInt() : 0;
}

[[nodiscard]] QString FormatWebxdcCardText(
		const QJsonObject &info,
		const QString &fallbackName,
		const QString &caption) {
	const auto name = info.value(u"name"_q).toString().trimmed();
	const auto doc = info.value(u"document"_q).toString().trimmed();
	const auto summary = info.value(u"summary"_q).toString().trimmed();
	QString header;
	if (!doc.isEmpty() && !name.isEmpty()) {
		header = u"%1 — %2"_q.arg(doc, name);
	} else if (!name.isEmpty()) {
		header = name;
	} else if (!fallbackName.isEmpty()) {
		header = fallbackName;
	} else {
		header = u"Webxdc App"_q;
	}
	QStringList lines;
	lines.push_back(header);
	if (!summary.isEmpty()) {
		lines.push_back(summary);
	}
	const auto trimmedCaption = caption.trimmed();
	if (!trimmedCaption.isEmpty() && trimmedCaption != header && trimmedCaption != summary) {
		lines.push_back(trimmedCaption);
	}
	return lines.join('\n');
}
struct PendingUpload {
	QString path;
	QString filename;
	std::shared_ptr<void> owner;
	bool forceFile = false;
	std::shared_ptr<PreparedSend> preparation;
};
struct PendingComposeBatch {
	std::shared_ptr<ComposeBatch> batch;
	ComposeBatch::State lastState = ComposeBatch::State::Preparing;
};
QHash<QString, PendingUpload> PendingUploads;

[[nodiscard]] QString PendingKey(uint64 peer, int64 msg) {
	return QString::number(peer) + ':' + QString::number(msg);
}

[[nodiscard]] bool LooksLikeTgs(
		const QString &mime,
		const QString &path,
		const QString &name = QString()) {
	return mime.compare(u"application/x-tgsticker"_q, Qt::CaseInsensitive) == 0
		|| path.toLower().endsWith(u".tgs"_q)
		|| name.toLower().endsWith(u".tgs"_q);
}

[[nodiscard]] bool LooksLikeWebmSticker(
		const QString &mime,
		const QString &path,
		const QString &name = QString()) {
	return mime.compare(u"video/webm"_q, Qt::CaseInsensitive) == 0
		|| path.toLower().endsWith(u".webm"_q)
		|| name.toLower().endsWith(u".webm"_q);
}

[[nodiscard]] bool LooksLikeGif(
		const QString &kind,
		const QString &mime,
		const QString &path,
		const QString &name = QString()) {
	if (LooksLikeTgs(mime, path, name) || LooksLikeWebmSticker(mime, path, name)) {
		return false;
	}
	if (kind == u"Gif"_q) {
		return true;
	}
	if (mime.compare(u"image/gif"_q, Qt::CaseInsensitive) == 0) {
		return true;
	}
	return path.toLower().endsWith(u".gif"_q)
		|| name.toLower().endsWith(u".gif"_q);
}

[[nodiscard]] bool LooksLikeSticker(
		const QString &kind,
		const QString &mime,
		const QString &path,
		const QString &name = QString()) {
	if (LooksLikeGif(kind, mime, path, name)) {
		return false;
	}
	return (kind == u"Sticker"_q)
		|| LooksLikeTgs(mime, path, name)
		|| LooksLikeWebmSticker(mime, path, name);
}

[[nodiscard]] bool LooksLikeImage(
		const QString &kind,
		const QString &mime,
		const QString &path,
		const QString &name = QString()) {
	if (LooksLikeGif(kind, mime, path, name)
		|| LooksLikeSticker(kind, mime, path, name)) {
		return false;
	}
	if (kind == u"Image"_q) {
		return true;
	}
	if (mime.startsWith(u"image/"_q, Qt::CaseInsensitive)) {
		return true;
	}
	const auto lower = path.toLower();
	return lower.endsWith(u".jpg"_q)
		|| lower.endsWith(u".jpeg"_q)
		|| lower.endsWith(u".png"_q)
		|| lower.endsWith(u".webp"_q)
		|| lower.endsWith(u".bmp"_q);
}

[[nodiscard]] bool LooksLikeVideo(
		const QString &kind,
		const QString &mime,
		const QString &path) {
	if (kind == u"Video"_q || mime.startsWith(u"video/"_q, Qt::CaseInsensitive)) {
		return true;
	}
	const auto lower = path.toLower();
	return lower.endsWith(u".mp4"_q)
		|| lower.endsWith(u".m4v"_q)
		|| lower.endsWith(u".mov"_q)
		|| lower.endsWith(u".webm"_q)
		|| lower.endsWith(u".mkv"_q)
		|| lower.endsWith(u".avi"_q);
}

[[nodiscard]] bool LooksLikeVoice(
		const QString &kind,
		const QString &mime,
		const QString &path) {
	if (kind == u"Voice"_q || kind == u"Audio"_q) {
		return true;
	}
	if (mime.startsWith(u"audio/"_q, Qt::CaseInsensitive)) {
		return true;
	}
	const auto lower = path.toLower();
	return lower.endsWith(u".ogg"_q)
		|| lower.endsWith(u".oga"_q)
		|| lower.endsWith(u".opus"_q)
		|| lower.endsWith(u".aac"_q)
		|| lower.endsWith(u".m4a"_q)
		|| lower.endsWith(u".mp3"_q)
		|| lower.endsWith(u".wav"_q);
}

[[nodiscard]] QString VoiceMime(const QString &mime, const QString &path) {
	if (mime.startsWith(u"audio/"_q, Qt::CaseInsensitive)) {
		return mime;
	}
	const auto lower = path.toLower();
	if (lower.endsWith(u".mp3"_q)) {
		return u"audio/mpeg"_q;
	}
	if (lower.endsWith(u".m4a"_q)) {
		return u"audio/mp4"_q;
	}
	if (lower.endsWith(u".aac"_q)) {
		return u"audio/aac"_q;
	}
	if (lower.endsWith(u".wav"_q)) {
		return u"audio/wav"_q;
	}
	return u"audio/ogg"_q;
}

[[nodiscard]] PhotoCache::Content ReadPhotoFile(
		quint64 photoId,
		const QString &path) {
	return PhotoImages.read(photoId, path, [](const QString &file) {
		const auto limit = PhotoData::SideLimit();
		auto read = Images::Read({
			.path = file,
			.maxSize = QSize(limit, limit),
			.returnContent = true,
		});
		return PhotoCache::Content(
			std::move(read.image),
			std::move(read.content));
	});
}

[[nodiscard]] MTPMessageMedia MakePhotoMedia(
		int id,
		const QString &path,
		int width,
		int height,
		qint64 bytes,
		int date) {
	const auto photoId = MessageMediaId(id);
	auto w = width;
	auto h = height;
	if (w <= 0 || h <= 0) {
		auto size = ReadPhotoDimensions(path);
		if (size.isEmpty()) {
			size = ReadPhotoFile(photoId, path).first.size();
		}
		w = size.width();
		h = size.height();
	}
	PhotoFiles.insert(photoId, path);
	// The file is not decoded here: this runs for each photo in a history page
	// and for each event on a message, shown or not. PhotoImage() decodes it
	// when a media view is created.
	const auto size = MTP_photoSize(
		MTP_string("y"),
		MTP_int(w > 0 ? w : 800),
		MTP_int(h > 0 ? h : 600),
		MTP_int(int(bytes)));
	return MTP_messageMediaPhoto(
		MTP_flags(MTPDmessageMediaPhoto::Flags(
			MTPDmessageMediaPhoto::Flag::f_photo)),
		MTP_photo(
			MTP_flags(0),
			MTP_long(photoId),
			MTP_long(1),
			MTP_bytes(QByteArray()),
			MTP_int(date),
			MTP_vector<MTPPhotoSize>(1, size),
			MTPVector<MTPVideoSize>(),
			MTP_int(2)),
		MTPint(),
		MTPDocument());
}

[[nodiscard]] MTPMessageMedia MakeWebxdcIconMedia(
		int id,
		const QString &path,
		int date) {
	const auto photoId = MessageMediaId(id);
	PhotoFiles.insert(photoId, path);
	constexpr auto kSide = 342;
	auto source = ::Images::Read({
		.path = path,
		.maxSize = QSize(kSide, kSide),
	}).image;
	if (source.isNull()) {
		return MakePhotoMedia(id, path, 171, 171, QFileInfo(path).size(), date);
	}
	const auto img = (source.width() > kSide || source.height() > kSide)
		? source.scaled(kSide, kSide, Qt::KeepAspectRatio, Qt::SmoothTransformation)
		: source;
	auto pngBytes = QByteArray();
	{
		auto buffer = QBuffer(&pngBytes);
		if (buffer.open(QIODevice::WriteOnly)) {
			img.save(&buffer, "PNG");
		}
	}
	KeepReadyPhoto(PhotoId(photoId), img, pngBytes);
	const auto size = pngBytes.isEmpty()
		? MTP_photoSize(
			MTP_string("y"),
			MTP_int(171),
			MTP_int(171),
			MTP_int(0))
		: MTP_photoCachedSize(
			MTP_string("y"),
			MTP_int(171),
			MTP_int(171),
			MTP_bytes(pngBytes));
	return MTP_messageMediaPhoto(
		MTP_flags(MTPDmessageMediaPhoto::Flags(
			MTPDmessageMediaPhoto::Flag::f_photo)),
		MTP_photo(
			MTP_flags(0),
			MTP_long(photoId),
			MTP_long(1),
			MTP_bytes(QByteArray()),
			MTP_int(date),
			MTP_vector<MTPPhotoSize>(1, size),
			MTPVector<MTPVideoSize>(),
			MTP_int(2)),
		MTPint(),
		MTPDocument());
}

[[nodiscard]] MTPMessageMedia MakeVoiceMedia(
		int id,
		const QString &path,
		const QString &mime,
		const QString &name,
		int durationMs,
		qint64 bytes,
		int date) {
	const auto documentId = MessageMediaId(id);
	DocumentFiles.insert(documentId, path);
	const auto seconds = (durationMs > 0)
		? std::max(1, (durationMs + 999) / 1000)
		: 0;
	auto fileName = name.isEmpty() ? QFileInfo(path).fileName() : name;
	const auto voiceMime = VoiceMime(mime, path);
	const auto lowerFile = fileName.toLower();
	const auto hasAudioExt = lowerFile.endsWith(u".ogg"_q)
		|| lowerFile.endsWith(u".opus"_q)
		|| lowerFile.endsWith(u".aac"_q)
		|| lowerFile.endsWith(u".m4a"_q)
		|| lowerFile.endsWith(u".mp3"_q)
		|| lowerFile.endsWith(u".wav"_q)
		|| lowerFile.endsWith(u".flac"_q)
		|| lowerFile.endsWith(u".amr"_q);
	if (!hasAudioExt) {
		const auto ext = voiceMime.contains(u"mpeg"_q)
			? u".mp3"_q
			: voiceMime.contains(u"mp4"_q)
			? u".m4a"_q
			: voiceMime.contains(u"aac"_q)
			? u".aac"_q
			: voiceMime.contains(u"wav"_q)
			? u".wav"_q
			: u".ogg"_q;
		fileName = (fileName.isEmpty() ? u"voice"_q : QFileInfo(fileName).completeBaseName()) + ext;
	}
	auto attributes = QVector<MTPDocumentAttribute>();
	attributes.push_back(MTP_documentAttributeAudio(
		MTP_flags(MTPDdocumentAttributeAudio::Flag::f_voice),
		MTP_int(seconds),
		MTPstring(),
		MTPstring(),
		MTPbytes()));
	attributes.push_back(MTP_documentAttributeFilename(MTP_string(fileName)));
	return MTP_messageMediaDocument(
		MTP_flags(MTPDmessageMediaDocument::Flags(
			MTPDmessageMediaDocument::Flag::f_document
			| MTPDmessageMediaDocument::Flag::f_voice)),
		MTP_document(
			MTP_flags(0),
			MTP_long(documentId),
			MTP_long(1),
			MTP_bytes(QByteArray()),
			MTP_int(date),
			MTP_string(voiceMime),
			MTP_long(bytes > 0 ? bytes : QFileInfo(path).size()),
			MTPVector<MTPPhotoSize>(),
			MTPVector<MTPVideoSize>(),
			MTP_int(2),
			MTP_vector<MTPDocumentAttribute>(attributes)),
		MTPVector<MTPDocument>(),
		MTPPhoto(),
		MTPint(),
		MTPint());
}

[[nodiscard]] MTPMessageMedia MakePendingDownloadMedia(
		int id,
		const QString &kind,
		const QString &mime,
		const QString &name,
		int durationMs,
		qint64 bytes,
		int date) {
	const auto documentId = MessageMediaId(id);
	const auto seconds = (durationMs > 0)
		? std::max(1, (durationMs + 999) / 1000)
		: 0;
	const auto isVoice = (kind == u"Voice"_q) || LooksLikeVoice(kind, mime, name);
	const auto isAudio = !isVoice && (kind == u"Audio"_q);
	auto displayName = name.trimmed();
	if (displayName.isEmpty()) {
		if (isVoice) {
			displayName = u"Voice message.ogg"_q;
		} else if (isAudio) {
			displayName = u"Audio"_q;
		} else if (kind == u"Video"_q) {
			displayName = u"Video"_q;
		} else if (kind == u"Image"_q) {
			displayName = u"Photo"_q;
		} else if (kind == u"Gif"_q) {
			displayName = u"GIF"_q;
		} else if (kind == u"Sticker"_q) {
			displayName = u"Sticker"_q;
		} else {
			displayName = u"File"_q;
		}
	}
	auto docMime = mime.trimmed();
	if (docMime.isEmpty()) {
		if (isVoice) {
			docMime = u"audio/ogg"_q;
		} else if (isAudio) {
			docMime = u"audio/mpeg"_q;
		} else if (kind == u"Video"_q) {
			docMime = u"video/mp4"_q;
		} else if (kind == u"Image"_q) {
			docMime = u"image/jpeg"_q;
		} else if (kind == u"Gif"_q) {
			docMime = u"image/gif"_q;
		} else {
			docMime = u"application/octet-stream"_q;
		}
	}
	auto attributes = QVector<MTPDocumentAttribute>();
	auto mediaFlags = MTPDmessageMediaDocument::Flags(
		MTPDmessageMediaDocument::Flag::f_document);
	if (isVoice) {
		mediaFlags |= MTPDmessageMediaDocument::Flag::f_voice;
		attributes.push_back(MTP_documentAttributeAudio(
			MTP_flags(MTPDdocumentAttributeAudio::Flag::f_voice),
			MTP_int(seconds),
			MTPstring(),
			MTPstring(),
			MTPbytes()));
	} else if (isAudio) {
		attributes.push_back(MTP_documentAttributeAudio(
			MTP_flags(MTPDdocumentAttributeAudio::Flag::f_title),
			MTP_int(seconds),
			MTP_string(displayName),
			MTPstring(),
			MTPbytes()));
	}
	attributes.push_back(MTP_documentAttributeFilename(MTP_string(displayName)));
	return MTP_messageMediaDocument(
		MTP_flags(mediaFlags),
		MTP_document(
			MTP_flags(0),
			MTP_long(documentId),
			MTP_long(1),
			MTP_bytes(QByteArray()),
			MTP_int(date),
			MTP_string(docMime),
			MTP_long(std::max<qint64>(0, bytes)),
			MTPVector<MTPPhotoSize>(),
			MTPVector<MTPVideoSize>(),
			MTP_int(2),
			MTP_vector<MTPDocumentAttribute>(attributes)),
		MTPVector<MTPDocument>(),
		MTPPhoto(),
		MTPint(),
		MTPint());
}

[[nodiscard]] bool IsCoreMediaPlaceholderText(
		const QString &text,
		const QString &kind) {
	const auto trimmed = text.trimmed();
	if (trimmed.isEmpty()) {
		return true;
	}
	if (trimmed.startsWith('[') && trimmed.endsWith(']')) {
		return true;
	}
	static const QStringList kPlaceholders = {
		u"Voice message"_q,
		u"\U0001F3A4 Voice message"_q,
		u"Audio"_q,
		u"\U0001F3B5 Audio"_q,
		u"Image"_q,
		u"\U0001F4F7 Image"_q,
		u"Photo"_q,
		u"Video"_q,
		u"\U0001F3A5 Video"_q,
		u"GIF"_q,
		u"Sticker"_q,
		u"File"_q,
		u"\U0001F4CE File"_q,
	};
	return kPlaceholders.contains(trimmed)
		|| (!kind.isEmpty() && trimmed.compare(kind, Qt::CaseInsensitive) == 0);
}

[[nodiscard]] MTPMessage MakeMessage(
		int id,
		int peerUser,
		bool out,
		const QString &text,
		int date,
		const MTPMessageMedia &media = MTP_messageMediaEmpty(),
		const MTPMessageReactions &reactions = MTPMessageReactions(),
		int replyId = 0,
		const QString &quoteText = QString(),
		bool edited = false) {
	auto flags = MTPDmessage::Flags(MTPDmessage::Flag::f_from_id);
	if (out) {
		flags |= MTPDmessage::Flag::f_out;
	}
	if (edited) {
		flags |= MTPDmessage::Flag::f_edit_date;
	}
	if (media.type() != mtpc_messageMediaEmpty) {
		flags |= MTPDmessage::Flag::f_media;
	}
	if (reactions.type() == mtpc_messageReactions) {
		flags |= MTPDmessage::Flag::f_reactions;
	}
	auto reply = MTPMessageReplyHeader();
	if (replyId > 0 || !quoteText.isEmpty()) {
		flags |= MTPDmessage::Flag::f_reply_to;
		using Flag = MTPDmessageReplyHeader::Flag;
		auto header = MTPDmessageReplyHeader::Flags(0);
		if (replyId > 0) {
			header |= Flag::f_reply_to_msg_id;
		}
		if (!quoteText.isEmpty()) {
			header |= Flag::f_quote | Flag::f_quote_text;
		}
		reply = MTP_messageReplyHeader(
			MTP_flags(header),
			replyId > 0 ? MTP_int(replyId) : MTPint(),
			MTPPeer(),
			MTPMessageFwdHeader(),
			MTPMessageMedia(),
			MTPint(),
			MTP_string(quoteText),
			MTPVector<MTPMessageEntity>(),
			MTPint(),
			MTPint(),
			MTPbytes(),
			MTPVector<MTPRichText>());
	}
	return MTP_message(
		MTP_flags(flags),
		MTP_int(id),
		MTP_peerUser(MTP_long(out ? kSelfUserId : peerUser)),
		MTPint(), // from_boosts_applied
		MTPstring(), // from_rank
		MTP_peerUser(MTP_long(peerUser)),
		MTPPeer(), // saved_peer_id
		MTPMessageFwdHeader(),
		MTPlong(), // via_bot_id
		MTPlong(), // via_business_bot_id
		MTPPeer(), // guestchat_via_from
		reply,
		MTP_int(date),
		MTP_string(text),
		media,
		MTPReplyMarkup(),
		MTP_vector<MTPMessageEntity>(),
		MTPint(), // views
		MTPint(), // forwards
		MTPMessageReplies(),
		edited ? MTP_int(date) : MTPint(), // edit_date
		MTPstring(), // post_author
		MTPlong(), // grouped_id
		reactions,
		MTPVector<MTPRestrictionReason>(),
		MTPint(), // ttl_period
		MTPint(), // quick_reply_shortcut_id
		MTPlong(), // effect
		MTPFactCheck(),
		MTPint(), // report_delivery_until_date
		MTPlong(), // paid_message_stars
		MTPSuggestedPost(),
		MTPint(), // schedule_repeat_period
		MTPstring(), // summary_from_language
		MTPRichMessage());
}

[[nodiscard]] MTPMessage MakeServiceMessage(
		int id,
		int peerUser,
		bool out,
		const QString &text,
		int date) {
	auto flags = MTPDmessageService::Flags(MTPDmessageService::Flag::f_from_id);
	if (out) {
		flags |= MTPDmessageService::Flag::f_out;
	}
	return MTP_messageService(
		MTP_flags(flags),
		MTP_int(id),
		MTP_peerUser(MTP_long(out ? kSelfUserId : peerUser)),
		MTP_peerUser(MTP_long(peerUser)),
		MTPPeer(),
		MTPMessageReplyHeader(),
		MTP_int(date),
		MTP_messageActionCustomAction(MTP_string(text)),
		MTPMessageReactions(),
		MTPint());
}

[[nodiscard]] MTPMessage MakeCallServiceMessage(
		int id,
		int peerUser,
		bool out,
		const QJsonObject &data,
		int date) {
	auto flags = MTPDmessageService::Flags(MTPDmessageService::Flag::f_from_id);
	if (out) {
		flags |= MTPDmessageService::Flag::f_out;
	}
	const auto text = data.value(u"text"_q).toString();
	const auto lower = text.toLower();
	const auto isVideo = lower.contains(u"video"_q);
	const auto durationMs = data.value(u"duration"_q).toInt();
	const auto durationSec = (durationMs > 0)
		? std::max(1, (durationMs + 500) / 1000)
		: 0;
	const auto reason = [&]() -> MTPPhoneCallDiscardReason {
		if (lower.contains(u"missed"_q)) {
			return MTP_phoneCallDiscardReasonMissed();
		} else if (lower.contains(u"declined"_q)
			|| lower.contains(u"cancel"_q)
			|| lower.contains(u"busy"_q)) {
			return MTP_phoneCallDiscardReasonBusy();
		}
		return MTP_phoneCallDiscardReasonHangup();
	}();
	auto callFlags = MTPDmessageActionPhoneCall::Flags(
		MTPDmessageActionPhoneCall::Flag::f_reason);
	if (isVideo) {
		callFlags |= MTPDmessageActionPhoneCall::Flag::f_video;
	}
	if (durationSec > 0) {
		callFlags |= MTPDmessageActionPhoneCall::Flag::f_duration;
	}
	return MTP_messageService(
		MTP_flags(flags),
		MTP_int(id),
		MTP_peerUser(MTP_long(out ? kSelfUserId : peerUser)),
		MTP_peerUser(MTP_long(peerUser)),
		MTPPeer(),
		MTPMessageReplyHeader(),
		MTP_int(date),
		MTP_messageActionPhoneCall(
			MTP_flags(callFlags),
			MTP_long(id),
			reason,
			MTP_int(durationSec)),
		MTPMessageReactions(),
		MTPint());
}

[[nodiscard]] MTPMessageReactions ReactionsFromJson(const QJsonObject &data) {
	const auto reactionsObj = data.value(u"reactions"_q).toObject();
	const auto list = reactionsObj.value(u"reactions"_q).toArray();
	auto counts = QVector<MTPReactionCount>();
	for (const auto &value : list) {
		const auto one = value.toObject();
		const auto emoji = one.value(u"emoji"_q).toString();
		const auto count = one.value(u"count"_q).toInt();
		if (emoji.isEmpty() || count < 1) {
			continue;
		}
		const auto mine = one.value(u"isFromSelf"_q).toBool();
		counts.push_back(MTP_reactionCount(
			MTP_flags(mine
				? MTPDreactionCount::Flag::f_chosen_order
				: MTPDreactionCount::Flags(0)),
			mine ? MTP_int(0) : MTPint(),
			MTP_reactionEmoji(MTP_string(emoji)),
			MTP_int(count)));
	}
	if (counts.isEmpty()) {
		return MTPMessageReactions();
	}
	const auto canSeeList = !reactionsObj.value(u"reactionsByContact"_q)
		.toObject().isEmpty();
	return MTP_messageReactions(
		MTP_flags(canSeeList
			? MTPDmessageReactions::Flag::f_can_see_list
			: MTPDmessageReactions::Flags(0)),
		MTP_vector<MTPReactionCount>(counts),
		MTPVector<MTPMessagePeerReaction>(),
		MTPVector<MTPMessageReactor>());
}

[[nodiscard]] MTPMessage MessageFromJson(
		int peerUser,
		const QJsonObject &data) {
	CoreMessages.insert(data.value(u"id"_q).toInt(), data);
	auto text = data.value(u"text"_q).toString();
	const auto kind = data.value(u"viewType"_q).toString();
	if (kind == u"Vcard"_q) {
		auto contact = data.value(u"vcardContact"_q).toObject();
		if (!contact.value(u"addr"_q).toString().isEmpty()) {
			contact.insert(u"file"_q, data.value(u"file"_q));
			SharedContacts.insert(data.value(u"id"_q).toInt(), contact);
			text.clear();
		}
	}
	const auto id = data.value(u"id"_q).toInt();
	const auto date = int(data.value(u"timestamp"_q).toInteger());
	if (kind == u"Call"_q) {
		return MakeCallServiceMessage(
			id,
			peerUser,
			data.value(u"fromId"_q).toInt() == 1,
			data,
			date);
	}
	if (data.value(u"isInfo"_q).toBool()) {
		return MakeServiceMessage(
			id,
			peerUser,
			data.value(u"fromId"_q).toInt() == 1,
			text,
			date);
	}
	const auto path = data.value(u"file"_q).toString();
	const auto mime = data.value(u"fileMime"_q).toString();
	const auto downloadState = data.value(u"downloadState"_q).toString();
	const auto caption = CoreCaptionBeforeDownloadNote(
		text,
		downloadState,
		data.value(u"fileName"_q).toString());
	const auto pendingDownload = (CanDownloadMessageState(downloadState)
		|| downloadState == u"InProgress"_q)
		&& (path.isEmpty() || !QFileInfo::exists(path));
	auto media = MTPMessageMedia(MTP_messageMediaEmpty());
	if (kind == u"Webxdc"_q) {
		const auto info = WebxdcInfos.value(id);
		const auto iconPath = WebxdcIcons.value(id);
		text = FormatWebxdcCardText(
			info,
			data.value(u"fileName"_q).toString(),
			caption.value_or(text));
		if (!iconPath.isEmpty() && QFileInfo::exists(iconPath)) {
			media = MakeWebxdcIconMedia(id, iconPath, date);
		}
	} else if (pendingDownload) {
		media = MakePendingDownloadMedia(
			id,
			kind,
			mime,
			data.value(u"fileName"_q).toString(),
			data.value(u"duration"_q).toInt(),
			data.value(u"fileBytes"_q).toInteger(),
			date);
		if (!caption && IsCoreMediaPlaceholderText(text, kind)) {
			text.clear();
		}
	} else if (!path.isEmpty()
		&& QFileInfo::exists(path)
		&& LooksLikeImage(kind, mime, path)) {
		media = MakePhotoMedia(
			id,
			path,
			data.value(u"dimensionsWidth"_q).toInt(),
			data.value(u"dimensionsHeight"_q).toInt(),
			QFileInfo(path).size(),
			date);
	} else if (!path.isEmpty()
		&& QFileInfo::exists(path)
		&& LooksLikeVoice(kind, mime, path)) {
		const auto named = data.value(u"fileBytes"_q).toInteger();
		media = MakeVoiceMedia(
			id,
			path,
			mime,
			data.value(u"fileName"_q).toString(),
			data.value(u"duration"_q).toInt(),
			named > 0 ? named : QFileInfo(path).size(),
			date);
	} else if (text.isEmpty() && !kind.isEmpty() && kind != u"Text"_q) {
		const auto name = data.value(u"fileName"_q).toString();
		text = name.isEmpty() ? u"[%1]"_q.arg(kind) : u"[%1] %2"_q.arg(kind, name);
	}
	if (caption
		&& kind != u"Webxdc"_q
		&& media.type() != mtpc_messageMediaEmpty) {
		text = *caption;
	}
	const auto quote = data.value(u"quote"_q).toObject();
	const auto quoteText = quote.value(u"text"_q).toString();
	// Core's parentId is email threading, not an explicit quote.
	const auto replyId = quote.value(u"messageId"_q).toInt();
	return MakeMessage(
		id,
		peerUser,
		data.value(u"fromId"_q).toInt() == 1,
		text,
		date,
		media,
		ReactionsFromJson(data),
		replyId,
		quoteText,
		data.value(u"isEdited"_q).toBool());
}

[[nodiscard]] QString SummaryTextFromChatListItem(const QJsonObject &item) {
	const auto sender = item.value(u"summaryText1"_q).toString();
	const auto text = item.value(u"summaryText2"_q).toString();
	return (sender.isEmpty() ? text : sender + u": "_q + text).left(160);
}

[[nodiscard]] MTPMessage MakePreviewMessageFromChatListItem(
		int peerUser,
		const QJsonObject &item) {
	const auto id = item.value(u"lastMessageId"_q).toInt();
	const auto lastUpdatedMs = item.value(u"lastUpdated"_q).toInteger();
	const auto date = lastUpdatedMs > 0 ? int(lastUpdatedMs / 1000) : 0;
	const auto status = item.value(u"summaryStatus"_q).toInt();
	const auto out = item.value(u"isSelfTalk"_q).toBool()
		|| (status >= 20 && status <= 28);
	if (item.value(u"lastMessageType"_q).toString() == u"Call"_q) {
		return MakeCallServiceMessage(
			id,
			peerUser,
			out,
			QJsonObject{ { u"text"_q, item.value(u"summaryText2"_q) } },
			date);
	}
	return MakeMessage(id, peerUser, out, SummaryTextFromChatListItem(item), date);
}

[[nodiscard]] MTPDialog MakeDialog(
		int peerUser,
		int topMessage,
		int unread,
		int firstUnread,
		bool pinned,
		bool muted,
		bool archived = false,
		bool outboxRead = true) {
	auto flags = MTPDdialog::Flags(0);
	if (pinned) {
		flags |= MTPDdialog::Flag::f_pinned;
	}
	if (archived) {
		flags |= MTPDdialog::Flag::f_folder_id;
	}
	// The unread snapshot can race a read/deletion, or its lookup can fail.
	// Keep a real history anchor instead of inventing message ID 1.
	const auto unreadAnchor = firstUnread > 0 ? firstUnread : topMessage;
	const auto readInbox = unread > 0 ? std::max(unreadAnchor - 1, 0) : topMessage;
	const auto readOutbox = outboxRead ? topMessage : std::max(topMessage - 1, 0);
	return MTP_dialog(
		MTP_flags(flags),
		MTP_peerUser(MTP_long(peerUser)),
		MTP_int(topMessage),
		MTP_int(std::max(readInbox, 0)),
		MTP_int(std::max(readOutbox, 0)),
		MTP_int(unread),
		MTP_int(0), // unread_mentions_count
		MTP_int(0), // unread_reactions_count
		MTP_int(0), // unread_poll_votes_count
		MTP_peerNotifySettings(
			MTP_flags(muted
				? MTPDpeerNotifySettings::Flags(
					MTPDpeerNotifySettings::Flag::f_mute_until)
				: MTPDpeerNotifySettings::Flags(0)),
			MTPBool(),
			MTPBool(),
			muted ? MTP_int(0x7fffffff) : MTPint(),
			MTPNotificationSound(),
			MTPNotificationSound(),
			MTPNotificationSound(),
			MTPBool(),
			MTPBool(),
			MTPNotificationSound(),
			MTPNotificationSound(),
			MTPNotificationSound()),
		MTPint(), // pts
		MTPDraftMessage(),
		archived ? MTP_int(Data::Folder::kId) : MTPint(), // folder_id
		MTPint()); // ttl_period
}

class WordReader {
public:
	explicit WordReader(const mtpBuffer &buffer)
	: _bytes(reinterpret_cast<const uchar*>(buffer.constData()))
	, _size(buffer.size() * 4)
	, _position(
		MTP::details::SerializedRequest::kMessageBodyPosition * 4) {
	}

	[[nodiscard]] bool ok() const {
		return _ok;
	}
	[[nodiscard]] uint32 u32() {
		if (_position + 4 > _size) {
			_ok = false;
			return 0;
		}
		const auto result = uint32(_bytes[_position])
			| (uint32(_bytes[_position + 1]) << 8)
			| (uint32(_bytes[_position + 2]) << 16)
			| (uint32(_bytes[_position + 3]) << 24);
		_position += 4;
		return result;
	}
	[[nodiscard]] int32 i32() {
		return int32(u32());
	}
	[[nodiscard]] int64 i64() {
		const auto low = uint64(u32());
		const auto high = uint64(u32());
		return int64(low | (high << 32));
	}
	[[nodiscard]] QString string() {
		if (_position >= _size) {
			_ok = false;
			return QString();
		}
		auto length = uint32(_bytes[_position]);
		auto header = 1;
		if (length >= 254) {
			if (_position + 4 > _size) {
				_ok = false;
				return QString();
			}
			length = uint32(_bytes[_position + 1])
				| (uint32(_bytes[_position + 2]) << 8)
				| (uint32(_bytes[_position + 3]) << 16);
			header = 4;
		}
		if (_position + header + length > _size) {
			_ok = false;
			return QString();
		}
		const auto result = QString::fromUtf8(
			reinterpret_cast<const char*>(_bytes + _position + header),
			int(length));
		const auto total = header + int(length);
		_position += (total + 3) & ~3;
		return result;
	}

private:
	const uchar *_bytes = nullptr;
	int _size = 0;
	int _position = 0;
	bool _ok = true;

};

[[nodiscard]] int ReadInputPeerUser(WordReader &reader) {
	const auto type = reader.u32();
	if (type == mtpc_inputPeerSelf) {
		return kSelfUserId;
	} else if (type == mtpc_inputPeerUser) {
		const auto id = reader.i64();
		reader.i64();
		return CoreChatUserId(uint64(id)).value_or(0);
	} else if (type == mtpc_inputPeerChat) {
		return CoreChatUserId(uint64(reader.i64())).value_or(0);
	}
	return 0;
}

class Bridge;
Bridge *GlobalBridge = nullptr;
QString GlobalSelfAddress;
QColor GlobalSelfAvatarColor;
QSet<uint64> GlobalSystemUsers;

bool RememberCoreChat(uint64 userId, const QJsonObject &json) {
	const auto membership = CoreChatMembershipFromJson(json, userId);
	if (!membership) {
		return false;
	}
	if (const auto direct = membership->direct) {
		if (*direct) {
			DirectChats.insert(userId);
		} else {
			DirectChats.remove(userId);
		}
	}
	if (const auto group = membership->group) {
		if (*group) {
			GroupChats.insert(userId);
		} else {
			GroupChats.remove(userId);
		}
	}
	if (membership->deviceTalk && !GlobalSystemUsers.contains(userId)) {
		GlobalSystemUsers.insert(userId);
		ComposerRevision = ComposerRevision.current() + 1;
	}
	if (const auto type = CoreJsonKnownChatType(
			json.value(u"chatType"_q))) {
		CoreChatTypes.insert(userId, *type);
	}
	return true;
}

class Bridge final {
public:
	Bridge(
		not_null<Main::Session*> session,
		std::shared_ptr<DeltaRpc> rpc,
		int accountId,
		const QString &selfName)
	: _session(session)
	, _rpc(std::move(rpc))
	, _accountId(accountId)
	, _selfName(selfName) {
		GlobalBridge = this;
		crl::on_main([guard = _alive, id = _accountId] {
			if (!guard.expired()) {
				SyncProfileTheme(CoreProfileThemeKey(id));
			}
		});
		_backups = std::make_unique<BackupTransfers>(_rpc);
		_permissions = std::make_unique<ChatSendPermissions>(
			[rpc = _rpc](QString method, QJsonArray params, DeltaRpc::Callback done) {
				rpc->call(method, params, std::move(done));
			},
			[] { ComposerRevision = ComposerRevision.current() + 1; });
		_replies = std::make_unique<ReplyStore>(
			[rpc = _rpc](QString method, QJsonArray params, DeltaRpc::Callback done) {
				rpc->call(method, params, std::move(done));
			}, nullptr);
		_drafts = std::make_shared<DraftStore>(_rpc, [=](QString error) {
			reportError(error);
		});
		_queues = std::make_shared<ComposeQueueStore>(_rpc);
		_queueSender = std::make_unique<ComposeQueueSender>(_rpc, _queues, _drafts);
		_profileActivity = std::make_unique<ProfileActivity>(
			[rpc = _rpc](QString method, QJsonArray params, DeltaRpc::Callback done) {
				rpc->call(method, params, std::move(done));
			}, [] { ProfileActivityRevision = ProfileActivityRevision.current() + 1; },
			[=](QString error) { reportError(error); });
		_reload.setSingleShot(true);
		_reload.setInterval(250);
		QObject::connect(&_reload, &QTimer::timeout, [=] {
			loadDialogs();
		});
		_partialReload.setSingleShot(true);
		_partialReload.setInterval(120);
		QObject::connect(&_partialReload, &QTimer::timeout, [=] {
			reloadDirtyChats();
		});
		_chatlistDiffTimer.setSingleShot(true);
		_chatlistDiffTimer.setInterval(200);
		QObject::connect(&_chatlistDiffTimer, &QTimer::timeout, [=] {
			diffChatlistEntries();
		});
		_draftDebounce.setSingleShot(true);
		_draftDebounce.setInterval(350);
		QObject::connect(&_draftDebounce, &QTimer::timeout, [=] {
			flushPendingDraft();
		});
		CleanupWebxdcStorage(_rpc);
	}
	~Bridge() {
		CloseWebxdcForAccount(_accountId);
		_accountScope.invalidate();
		_backups.reset();
		if (GlobalBridge == this) {
			PendingUploads.clear();
			PhotoImages.clear();
			GlobalBridge = nullptr;
			ProfileActivityRevision = ProfileActivityRevision.current() + 1;
			GlobalSelfAvatarColor = QColor();
			CoreMessages.clear();
			CoreReadReceipts.clear();
			CoreSummaryStatuses.clear();
			WebxdcInfos.clear();
			WebxdcIcons.clear();
			WebxdcFetching.clear();
			WebxdcIconFetching.clear();
			WebxdcIconWaiters.clear();
			CoreChatTypes.clear();
		}
	}

	void call(const QString &method, const QJsonArray &params, DeltaRpc::Callback done) {
		_rpc->call(method, params, _accountScope.bind([=](QJsonObject reply) {
			if (done) done(std::move(reply));
		}));
	}

	void reportError(const QString &error) {
		for (const auto &window : _session->windows()) {
			window->showToast(error);
		}
	}

	void deleteHistory(
			bool self,
			int userId,
			bool justClear,
			bool revoke,
			Fn<void(HistoryDeletionResult)> done,
			std::optional<HistoryDateRange> dates) {
		DeleteChatHistory(_rpc, _accountScope, _accountId,
			chatForPeerUser(self ? kSelfUserId : userId),
			!justClear && !self, revoke, [=](HistoryDeletionResult result) {
				for (const auto id : result.deletedIds) markDeleted(id);
				_reload.start();
				if (!result.error.isEmpty()) reportError(result.error);
				if (done) done(std::move(result));
			}, dates);
	}

	void flushPendingDraft() {
		_draftDebounce.stop();
		if (!_pendingDraft) return;
		const auto pending = *std::exchange(_pendingDraft, std::nullopt);
		if (pending.accountId == _accountId && pending.chatId > 0) {
			_drafts->save(pending.accountId, pending.chatId, pending.text, pending.quotedMessageId);
		}
	}

	void saveDraft(int userId, const QString &text, int quotedMessageId) {
		const auto chatId = chatForPeerUser(userId);
		if (_queueRuns.contains({ _accountId, chatId }) || _batches.contains({ _accountId, chatId })) return;
		if (chatId <= 0) return;
		if (_pendingDraft && (_pendingDraft->chatId != chatId || _pendingDraft->accountId != _accountId)) {
			flushPendingDraft();
		}
		if (text.isEmpty() && !quotedMessageId) {
			_pendingDraft.reset();
			_draftDebounce.stop();
			_drafts->save(_accountId, chatId, text, quotedMessageId);
			return;
		}
		_pendingDraft = PendingDraft{ _accountId, chatId, text, quotedMessageId };
		_draftDebounce.start();
	}

	void sendNotificationReply(uint64 userId, QString text) {
		if (!userId || userId > uint64(std::numeric_limits<int>::max())) return;
		const auto chat = chatForPeerUser(int(userId));
		const auto current = _accountScope.guard();
		const auto alive = _alive;
		SubmitAuthorizedReply(
			*_replies,
			*_permissions,
			_accountScope,
			_accountId,
			chat,
			std::move(text),
			[=](int id, QString error) {
				if (alive.expired()) return;
				if (!current()) {
					if (!error.isEmpty()) reportError(kCoreSendReplyAccountChanged);
					return;
				}
				if (id > 0) addIncoming(chat, id);
				if (!error.isEmpty()) reportError(error);
			});
	}

	void ensureSelfChat(Fn<void(int)> done = nullptr) {
		if (_selfChat > 0) {
			if (done) done(_selfChat);
			return;
		}
		const auto guard = _alive;
		const auto epoch = _dialogsEpoch;
		const auto accountId = _accountId;
		const auto applySelf = [=](int id) {
			if (guard.expired() || epoch != _dialogsEpoch || accountId != _accountId) {
				if (done) done(0);
				return;
			}
			if (id > 0) {
				const auto wasZero = (_selfChat <= 0);
				_selfChat = id;
				_permissions->ensure(_accountScope, _accountId, _selfChat);
				if (wasZero) {
					ComposerRevision = ComposerRevision.current() + 1;
				}
			}
			if (done) done(_selfChat);
		};
		call(u"get_chat_id_by_contact_id"_q, { accountId, 1 }, [=](QJsonObject selfReply) {
			if (guard.expired() || epoch != _dialogsEpoch || accountId != _accountId) {
				if (done) done(0);
				return;
			}
			const auto id = HasError(selfReply) ? 0 : selfReply.value(u"result"_q).toInt();
			if (id > 0) {
				applySelf(id);
				return;
			}
			call(u"create_chat_by_contact_id"_q, { accountId, 1 }, [=](QJsonObject created) {
				const auto cid = HasError(created) ? 0 : created.value(u"result"_q).toInt();
				applySelf(cid);
			});
		});
	}

	void confirmOutgoing(int userId, Fn<void(int, QString)> done) {
		const auto guard = _alive;
		const auto epoch = _dialogsEpoch;
		const auto accountId = _accountId;
		const auto checkChat = [=](int chat) {
			if (guard.expired() || epoch != _dialogsEpoch || accountId != _accountId) {
				done(0, u"Account changed."_q);
				return;
			}
			if (chat <= 0) {
				done(0, kCoreSendUnknown);
				return;
			}
			if (_permissions->sendable(accountId, chat)) {
				done(chat, {});
				return;
			}
			if (_permissions->known(accountId, chat) == false
				|| _permissions->contactRequest(accountId, chat) == true) {
				done(0, CoreSendUnavailable(
					_permissions->known(accountId, chat),
					_permissions->contactRequest(accountId, chat)));
				return;
			}
			_permissions->observe(_accountScope, accountId, chat, [=](std::optional<bool> canSend) {
				if (guard.expired() || epoch != _dialogsEpoch || accountId != _accountId) {
					done(0, u"Account changed."_q);
					return;
				}
				if (_permissions->sendable(accountId, chat)) {
					done(chat, {});
					return;
				}
				if (userId == kSelfUserId
					&& chat == _selfChat
					&& !canSend.has_value()
					&& _permissions->contactRequest(accountId, chat) != true) {
					done(chat, {});
					return;
				}
				done(0, CoreSendUnavailable(
					canSend,
					_permissions->contactRequest(accountId, chat)));
			});
		};
		const auto chat = chatForPeerUser(userId);
		if (chat <= 0 && userId == kSelfUserId) {
			ensureSelfChat(checkChat);
		} else {
			checkChat(chat);
		}
	}

	void watchComposerChat(int userId) {
		if (userId == kSelfUserId && _selfChat <= 0) {
			ensureSelfChat([=](int resolved) {
				if (resolved > 0) {
					watchComposerChat(kSelfUserId);
				}
			});
			return;
		}
		const auto chat = (userId > 0) ? chatForPeerUser(userId) : 0;
		const auto changed = (_permissionFocus != chat);
		_permissionFocus = chat;
		if (chat <= 0) return;
		if (changed) {
			_permissions->watch(_accountScope, _accountId, chat);
		} else {
			_permissions->ensure(_accountScope, _accountId, chat);
		}
	}

	void observeComposerChat(int userId) {
		const auto chat = chatForPeerUser(userId);
		if (chat > 0) _permissions->observe(_accountScope, _accountId, chat);
	}

	void loadSavedReplies(Fn<void(std::vector<SavedReply>, QString)> done) {
		const auto current = _accountScope.guard();
		_replies->load(_accountId, [=](std::vector<SavedReply> replies, QString error) {
			if (!current()) return;
			for (auto &reply : replies) {
				reply.chatName = _names.value(reply.chat, u"Conversation unavailable"_q);
				reply.userId = _names.contains(reply.chat) ? peerUserForChat(reply.chat) : 0;
			}
			done(std::move(replies), std::move(error));
		});
	}

	void changeSavedReply(SavedReply reviewed, bool discard, Fn<void(QString)> done) {
		if (_switching) { done(u"Wait for the profile switch to finish."_q); return; }
		const auto current = _accountScope.guard();
		const auto chat = reviewed.chat;
		const auto finished = [=](int id, QString error) {
			if (!current()) return;
			if (!discard && id > 0) addIncoming(chat, id);
			done(std::move(error));
		};
		if (discard) {
			_replies->discard(_accountId, std::move(reviewed), finished);
			return;
		}
		_permissions->observe(_accountScope, _accountId, chat, [=](std::optional<bool> canSend) {
			if (!current()) {
				done(u"Account changed."_q);
				return;
			}
			if (_permissions->sendable(_accountId, chat)) {
				_replies->send(_accountId, std::move(reviewed), finished);
			} else {
				done(CoreSendUnavailable(
					canSend,
					_permissions->contactRequest(_accountId, chat)));
			}
		});
	}

	void noticeSavedReplies() {
		const auto current = _accountScope.guard();
		_replies->load(_accountId, [=](std::vector<SavedReply> replies, QString error) {
			if (!current()) return;
			if (!error.isEmpty()) reportError(error);
			else if (!replies.empty()) reportError(u"Notification replies need review. Open Saved replies from the main menu."_q);
		});
	}

	void loadDraft(int userId, Fn<void(ComposeDraft)> done) {
		const auto guard = _alive;
		const auto epoch = _dialogsEpoch;
		_drafts->load(_accountId, chatForPeerUser(userId), [=](ComposeDraft draft, QString error) {
			if (guard.expired() || epoch != _dialogsEpoch || !error.isEmpty()) return;
			done(std::move(draft));
			ComposerRevision = ComposerRevision.current() + 1;
		});
	}

	bool composerWritable(int userId) const {
		const auto chat = chatForPeerUser(userId);
		const auto i = _preparations.find({ _accountId, chat });
		const auto preparation = (i != _preparations.end()) ? i->second.lock() : nullptr;
		return !_switching && _rpc->running()
			&& (!preparation || preparation->finished)
			&& !_batches.contains({ _accountId, chat })
			&& !_queueRuns.contains({ _accountId, chat })
			&& !_drafts->sending(_accountId, chatForPeerUser(userId));
	}

	[[nodiscard]] std::optional<bool> composerSendKnown(int userId) const {
		return _permissions->known(_accountId, chatForPeerUser(userId));
	}

	[[nodiscard]] bool composerSendAllowed(int userId) const {
		return _permissions->sendable(_accountId, chatForPeerUser(userId));
	}

	[[nodiscard]] std::optional<bool> composerContactRequest(int userId) const {
		return _permissions->contactRequest(_accountId, chatForPeerUser(userId));
	}

	[[nodiscard]] bool composerDeclineIsBlock(int userId) const {
		return _permissions->knownType(_accountId, chatForPeerUser(userId))
			== CoreChatType::Single;
	}

	[[nodiscard]] bool composerCanDeclineContactRequest(int userId) const {
		const auto chat = chatForPeerUser(userId);
		const auto type = _permissions->knownType(_accountId, chat);
		return _permissions->contactRequest(_accountId, chat) == true
			&& type
			&& *type != CoreChatType::OutBroadcast;
	}

	[[nodiscard]] bool composerDeclineNeedsDeletionConfirm(int userId) const {
		return _permissions->knownType(_accountId, chatForPeerUser(userId))
			== CoreChatType::Group;
	}

	[[nodiscard]] bool contactRequestBusy(int userId) const {
		return _pendingContactRequests.contains(
			{ _accountId, chatForPeerUser(userId) });
	}

	QString outgoingDenied(int userId) {
		const auto chat = chatForPeerUser(userId);
		if (_permissions->sendable(_accountId, chat)) return {};
		if (userId == kSelfUserId && chat <= 0) {
			ensureSelfChat();
		} else {
			_permissions->observe(_accountScope, _accountId, chat);
		}
		return CoreSendUnavailable(
			_permissions->known(_accountId, chat),
			_permissions->contactRequest(_accountId, chat));
	}

	AccountInventoryRequest contactRequestRpc() const {
		return [rpc = _rpc](QString method, QJsonArray params, DeltaRpc::Callback done) {
			rpc->call(method, params, std::move(done));
		};
	}

	void unselectChat(int chat) {
		const auto peer = peerFromUser(UserId(peerUserForChat(chat)));
		for (const auto &window : _session->windows()) {
			if (window->activeChatCurrent().peer() == _session->data().peer(peer)) {
				window->clearSectionStack(Window::SectionShow(
					Window::SectionShow::Way::ClearStack, anim::type::instant));
			}
		}
	}

	void finishContactRequest(
			int chat,
			ContactRequestAction action,
			ContactRequestResult result,
			Fn<void(QString)> done) {
		if (!ContactRequestSucceeded(result)) {
			_pendingContactRequests.erase({ _accountId, chat });
			ComposerRevision = ComposerRevision.current() + 1;
			if (done) {
				done(result.error.isEmpty()
					? kContactRequestUnverified
					: result.error);
			}
			return;
		}
		if (action == ContactRequestAction::Decline) {
			_pendingContactRequests.erase({ _accountId, chat });
			ComposerRevision = ComposerRevision.current() + 1;
			if (_permissions->knownType(_accountId, chat) == CoreChatType::Group) {
				_permissions->forget(_accountId, chat);
			} else if (_permissions->watching(_accountId, chat)) {
				_permissions->refresh(_accountScope, _accountId, chat);
			}
			unselectChat(chat);
			_reload.start();
			if (done) done({});
			return;
		}
		const auto current = _accountScope.guard();
		const auto alive = _alive;
		const auto account = _accountId;
		_reload.start();
		_permissions->refresh(_accountScope, account, chat);
		_permissions->observe(
			_accountScope,
			account,
			chat,
			[=](std::optional<bool> canSend) {
				if (alive.expired() || !current()) return;
				_pendingContactRequests.erase({ account, chat });
				ComposerRevision = ComposerRevision.current() + 1;
				if (done) {
					done(canSend.has_value() ? QString() : kCoreSendUnknown);
				}
			});
	}

	bool beginContactRequest(int userId, int &chat, Fn<void(QString)> done) {
		chat = chatForPeerUser(userId);
		if (chat <= 0 || userId <= 0) {
			if (done) done(kContactRequestUnavailable);
			return false;
		}
		const auto key = std::pair<int, int>{ _accountId, chat };
		if (_pendingContactRequests.contains(key)) {
			if (done) done(u"Wait for the current request change to finish."_q);
			return false;
		}
		_pendingContactRequests.insert(key);
		ComposerRevision = ComposerRevision.current() + 1;
		return true;
	}

	void acceptContactRequest(int userId, Fn<void(QString)> done) {
		auto chat = 0;
		if (!beginContactRequest(userId, chat, done)) return;
		const auto current = _accountScope.guard();
		const auto alive = _alive;
		AcceptCoreContactRequest(
			contactRequestRpc(),
			_accountScope,
			_accountId,
			chat,
			[=](ContactRequestResult result) {
				if (alive.expired()) return;
				if (!current()) {
					_pendingContactRequests.erase({ _accountId, chat });
					return;
				}
				finishContactRequest(
					chat,
					ContactRequestAction::Accept,
					std::move(result),
					done);
			});
	}

	void declineContactRequest(int userId, bool confirmed, Fn<void(QString)> done) {
		auto chat = 0;
		if (!beginContactRequest(userId, chat, done)) return;
		ContactRequestDeletionReview review;
		if (confirmed
			&& _permissions->knownType(_accountId, chat) == CoreChatType::Group) {
			review.chatId = chat;
			review.type = CoreChatType::Group;
			review.confirmed = true;
		}
		const auto current = _accountScope.guard();
		const auto alive = _alive;
		DeclineCoreContactRequest(
			contactRequestRpc(),
			_accountScope,
			_accountId,
			chat,
			review,
			[=](ContactRequestResult result) {
				if (alive.expired()) return;
				if (!current()) {
					_pendingContactRequests.erase({ _accountId, chat });
					return;
				}
				finishContactRequest(
					chat,
					ContactRequestAction::Decline,
					std::move(result),
					done);
			});
	}

	void loadComposeQueue(int userId, Fn<void(ComposeQueue, QString)> done) {
		const auto guard = _alive;
		const auto current = _accountScope.guard();
		const auto revision = ComposerRevision.current();
		_queues->inspect(_accountId, chatForPeerUser(userId),
			[=](ComposeQueue queue, QString error) {
				if (guard.expired() || !current() || !done) return;
				if (revision != ComposerRevision.current()) {
					done({}, u"The compose state changed. Review the queued messages again."_q);
				} else done(std::move(queue), std::move(error));
			});
	}

	void finishComposeQueue(int account, int chat, int userId,
			std::function<bool()> current, QString error, Fn<void(bool)> done) {
		const auto guard = _alive;
		_drafts->reload(account, chat, [=](ComposeDraft draft, QString readError) {
			if (guard.expired()) return;
			if (!current()) {
				_queueRuns.erase({ account, chat });
				ComposerRevision = ComposerRevision.current() + 1;
				return;
			}
			const auto peer = peerFromUser(UserId(userId));
			if (readError.isEmpty()) {
				if (const auto history = _session->data().historyLoaded(peer)) {
					history->clearLocalDraft({}, {});
					history->clearCloudDraft({}, {});
					if (!draft.text.isEmpty() || draft.quotedMessageId) {
						auto restored = Data::Draft(TextWithTags{ draft.text },
							FullReplyTo{ .messageId = draft.quotedMessageId > 0
								? FullMsgId(peer, MsgId(draft.quotedMessageId)) : FullMsgId() },
							SuggestOptions(), MessageCursor(), Data::WebPageDraft());
						history->createCloudDraft({}, {}, &restored);
					}
					history->applyCloudDraft({}, {});
				}
			}
			const auto failure = !error.isEmpty() ? error : readError;
			if (!failure.isEmpty()) reportError(failure);
			_queueRuns.erase({ account, chat });
			ComposerRevision = ComposerRevision.current() + 1;
			if (done) done(failure.isEmpty());
		});
	}

	void advanceComposeQueue(int account, int chat, int userId,
			std::function<bool()> current, ComposeQueue queue, Fn<void(bool)> done) {
		if (!current() || queue.entries.empty()) {
			finishComposeQueue(account, chat, userId, current, {}, std::move(done));
			return;
		}
		if (!_permissions->sendable(account, chat)) {
			_permissions->observe(_accountScope, account, chat);
			finishComposeQueue(
				account,
				chat,
				userId,
				current,
				CoreSendUnavailable(
					_permissions->known(account, chat),
					_permissions->contactRequest(account, chat)),
				std::move(done));
			return;
		}
		const auto guard = _alive;
		_queueSender->sendNext(account, chat, queue.id, queue.entries.front().id,
			[=](int id, ComposeQueue remaining, QString error) {
				if (guard.expired()) return;
				if (current() && id > 0 && !_deletedMessages.contains(id)) addIncoming(chat, id);
				if (!error.isEmpty()) {
					finishComposeQueue(account, chat, userId, current, std::move(error), done);
				} else {
					advanceComposeQueue(account, chat, userId, current, std::move(remaining), done);
				}
			});
	}

	void sendComposeQueue(int userId, ComposeQueue reviewed, Fn<void(bool)> done) {
		if (!composerWritable(userId) || reviewed.entries.empty()) return;
		if (const auto error = outgoingDenied(userId); !error.isEmpty()) {
			reportError(error);
			return;
		}
		const auto chat = chatForPeerUser(userId);
		_queueRuns.insert({ _accountId, chat });
		ComposerRevision = ComposerRevision.current() + 1;
		advanceComposeQueue(_accountId, chat, userId, _accountScope.guard(), std::move(reviewed), std::move(done));
	}

	void discardComposeQueueEntry(int userId, ComposeQueue reviewed, Fn<void(bool)> done) {
		if (!composerWritable(userId) || reviewed.entries.empty()) return;
		const auto account = _accountId;
		const auto chat = chatForPeerUser(userId);
		const auto guard = _alive;
		const auto current = _accountScope.guard();
		_queueRuns.insert({ account, chat });
		ComposerRevision = ComposerRevision.current() + 1;
		_queueSender->discardNext(account, chat, reviewed.id, reviewed.entries.front().id,
			[=](int, ComposeQueue, QString error) {
				if (!guard.expired()) finishComposeQueue(account, chat, userId, current, std::move(error), done);
			});
	}

	std::shared_ptr<ComposeBatch> pendingPreparedBatch(int userId) const {
		const auto i = _batches.find({ _accountId, chatForPeerUser(userId) });
		return (i != _batches.end()) ? i->second.batch : nullptr;
	}

	void checkNewAttachmentBatch(int userId, Fn<void(QString)> done) {
		const auto guard = _alive;
		const auto current = _accountScope.guard();
		confirmOutgoing(userId, [=](int chat, QString error) {
			if (guard.expired() || !current()) return;
			if (!error.isEmpty() || chat <= 0) {
				done(error.isEmpty() ? kCoreSendUnknown : error);
				return;
			}
			const auto preparation = beginPreparedSend(userId);
			if (!preparation) { done(u"Wait for the current compose operation before adding a batch."_q); return; }
			const auto account = _accountId;
			const auto finish = [=](QString err) {
				preparation->owned = true;
				preparation->finished = true;
				done(std::move(err));
				ComposerRevision = ComposerRevision.current() + 1;
			};
			_queues->load(account, chat, [=](ComposeQueue queue, QString err) {
				if (guard.expired() || !current()) return;
				if (!err.isEmpty() || !queue.entries.empty()) {
					finish(err.isEmpty() ? u"Review the saved message queue before adding another batch."_q : err);
					return;
				}
				_drafts->settle(account, chat, [=](QString err) {
					if (guard.expired() || !current()) return;
					if (!err.isEmpty()) { finish(err); return; }
					_drafts->reload(account, chat, [=](ComposeDraft draft, QString err) {
						if (guard.expired() || !current()) return;
						finish(!err.isEmpty() ? err : !draft.file.isEmpty()
							? u"Review the saved attachment before adding another batch."_q : QString());
					});
				});
			});
		});
	}

	std::shared_ptr<ComposeBatch> beginPreparedBatch(int userId,
			std::vector<ComposeDraft> selection, Fn<void(bool)> done,
			std::vector<ForwardSource> forwards) {
		if (!composerWritable(userId)) return {};
		if (!_permissions->sendable(_accountId, chatForPeerUser(userId))) return {};
		const auto offset = selection.size();
		for (const auto &source : forwards) {
			if (source.chat <= 0 || source.message <= 0) return {};
			selection.push_back({ u"Forwarded message"_q });
		}
		const auto chat = chatForPeerUser(userId);
		const auto key = std::make_pair(_accountId, chat);
		const auto guard = _alive;
		const auto current = _accountScope.guard();
		const auto identity = std::make_shared<std::weak_ptr<ComposeBatch>>();
		auto batch = ComposeBatch::Create(_queues, _accountId, chat, std::move(selection), [=] {
			if (guard.expired()) return;
			const auto batch = identity->lock();
			const auto i = _batches.find(key);
			if (!batch || i == _batches.end() || i->second.batch != batch) return;
			const auto state = batch->state();
			const auto changed = i->second.lastState != state;
			i->second.lastState = state;
			if (state == ComposeBatch::State::Saved && current() && !batch->reconciled()) {
				_drafts->settle(key.first, key.second, [=](QString error) {
					if (guard.expired()) return;
					const auto i = _batches.find(key);
					if (i == _batches.end() || i->second.batch != batch) return;
					_batches.erase(i);
					if (current() && error.isEmpty()) sendComposeQueue(userId, batch->queue(), done);
					else {
						ComposerRevision = ComposerRevision.current() + 1;
						if (current()) {
							reportError(error);
							if (done) done(false);
						}
					}
				});
				return;
			}
			if (state == ComposeBatch::State::Saved || state == ComposeBatch::State::Discarded) {
				_batches.erase(i);
				if (state == ComposeBatch::State::Discarded) _session->uploader().cancelComposeBatch(batch);
				ComposerRevision = ComposerRevision.current() + 1;
				if (current() && state == ComposeBatch::State::Saved) {
					reportError(u"The messages are saved. Use the attachment button to review and send them."_q);
				}
				if (done && current()) done(false);
			} else {
				ComposerRevision = ComposerRevision.current() + 1;
				if (changed && current() && state == ComposeBatch::State::Failed) reportError(batch->error());
			}
		});
		if (!batch) return {};
		*identity = batch;
		_batches.emplace(key, PendingComposeBatch{ batch });
		ComposerRevision = ComposerRevision.current() + 1;
		for (auto index = size_t(0); index != forwards.size(); ++index) {
			batch->preparedForward(offset + index, forwards[index]);
		}
		return batch;
	}

	std::optional<std::vector<ForwardSource>> collectForwardSources(
			const std::vector<not_null<HistoryItem*>> &items) const {
		auto result = std::vector<ForwardSource>();
		for (const auto item : items) {
			if (&item->history()->session() != _session.get() || !item->history()->peer->isUser()
				|| !IsServerMsgId(item->id) || _deletedMessages.contains(int(item->id.bare))) return std::nullopt;
			const auto chat = chatForPeerUser(int(peerToUser(item->history()->peer->id).bare));
			if (chat <= 0) return std::nullopt;
			result.push_back({ chat, int(item->id.bare) });
		}
		return result;
	}

	std::shared_ptr<PreparedSend> beginPreparedSend(int userId) {
		if (!composerWritable(userId)) return {};
		const auto chat = chatForPeerUser(userId);
		if (chat <= 0 || !_permissions->sendable(_accountId, chat)) return {};
		auto result = std::make_shared<PreparedSend>();
		result->account = _accountId;
		result->chat = chat;
		result->epoch = _dialogsEpoch;
		const auto guard = _alive;
		result->released = [=] {
			// The final preparation owner may be released by a worker thread.
			crl::on_main([=] {
				if (!guard.expired()) ComposerRevision = ComposerRevision.current() + 1;
			});
		};
		_preparations[{ _accountId, chat }] = result;
		ComposerRevision = ComposerRevision.current() + 1;
		return result;
	}

	bool hasUnsavedPreparation() const {
		if (!_batches.empty()) return true;
		for (const auto &[key, weak] : _preparations) {
			const auto preparation = weak.lock();
			if (preparation && !preparation->owned) return true;
		}
		return false;
	}

	bool preparingSendPreventsQuit() {
		if (_replies->hasUnsaved()) {
			reportError(u"A notification reply has not finished saving. Open Saved replies in its profile to send or dismiss it before quitting."_q);
			return true;
		}
		if (!_drafts->preparingSend() && !hasUnsavedPreparation()) return false;
		reportError(u"A message has not finished saving. Wait for it to finish, or remove the failed attachment before quitting."_q);
		return true;
	}

	void sendPreparedFile(std::shared_ptr<PreparedSend> preparation,
			ComposeDraft draft, Fn<void(int, QString)> done) {
		if (preparation->account != _accountId || preparation->epoch != _dialogsEpoch) {
			done(0, u"The attachment belongs to an earlier profile view."_q);
			return;
		}
		if (!_permissions->sendable(preparation->account, preparation->chat)) {
			_permissions->observe(_accountScope, preparation->account, preparation->chat);
			done(0, CoreSendUnavailable(
				_permissions->known(preparation->account, preparation->chat),
				_permissions->contactRequest(preparation->account, preparation->chat)));
			return;
		}
		const auto guard = _alive;
		const auto finished = [=](int id, QString error) {
			if (guard.expired()) return;
			if (preparation->account == _accountId && preparation->epoch == _dialogsEpoch) {
				if (id > 0 && !_deletedMessages.contains(id) && !CoreMessages.contains(id)) {
					CoreMessages.insert(id, QJsonObject{{ u"state"_q, 20 }});
				}
				done(id, std::move(error));
				if (id > 0 && !_deletedMessages.contains(id)) addIncoming(preparation->chat, id);
			}
			preparation->finished = preparation->owned;
			ComposerRevision = ComposerRevision.current() + 1;
		};
		_drafts->sendAttachment(preparation->account, preparation->chat, std::move(draft),
			[=](int id, QString error) {
				if (guard.expired()) return;
				if (id <= 0 && preparation->owned) {
					// A failed reply may follow a committed send. Restore only the
					// draft Core still reports, never the old pre-send snapshot.
					_drafts->load(preparation->account, preparation->chat,
						[=](ComposeDraft current, QString loadError) {
							if (guard.expired()) return;
							preparation->saved = loadError.isEmpty() ? std::move(current) : ComposeDraft();
							finished(id, error);
						});
				} else {
					finished(id, std::move(error));
				}
			}, [=](ComposeDraft saved) {
				if (guard.expired()) return;
				preparation->saved = std::move(saved);
				preparation->owned = true;
			});
		ComposerRevision = ComposerRevision.current() + 1;
	}

	void sendComposerDraft(int userId, ComposeDraft draft, Fn<void(bool)> done) {
		if (!composerWritable(userId)) return;
		const auto account = _accountId;
		const auto epoch = _dialogsEpoch;
		const auto guard = _alive;
		confirmOutgoing(userId, [=, draft = std::move(draft)](int chat, QString error) mutable {
			if (guard.expired()) return;
			if (!error.isEmpty() || chat <= 0) {
				reportError(error.isEmpty() ? kCoreSendUnknown : error);
				if (epoch == _dialogsEpoch && done) done(false);
				return;
			}
			const auto completed = [=](int id, QString sendError) {
				if (guard.expired()) return;
				LOG(("Delta: sendComposer user=%1 chat=%2 id=%3 err=%4")
					.arg(userId)
					.arg(chat)
					.arg(id)
					.arg(sendError.isEmpty() ? 0 : 1));
				if (!sendError.isEmpty()) reportError(sendError);
				if (account == _accountId) {
					if (id > 0) {
						if (const auto history = _session->data().historyLoaded(peerFromUser(UserId(userId)))) {
							history->clearLocalDraft({}, {});
							history->clearCloudDraft({}, {});
							history->applyCloudDraft({}, {});
						}
						if (!_deletedMessages.contains(id)) {
							addSentMessage(chat, id, [=] {
								if (!guard.expired() && epoch == _dialogsEpoch && done) {
									done(true);
								}
							});
							ComposerRevision = ComposerRevision.current() + 1;
							return;
						}
					}
					if (epoch == _dialogsEpoch && done) done(id > 0);
				}
				ComposerRevision = ComposerRevision.current() + 1;
			};
			if (draft.file.isEmpty()) {
				_drafts->sendText(account, chat, draft.text, draft.quotedMessageId, completed);
			} else {
				_drafts->sendAttachment(account, chat, std::move(draft), completed);
			}
			ComposerRevision = ComposerRevision.current() + 1;
		});
	}

	void discardDraftAttachment(int userId, const QString &file, Fn<void(bool)> done) {
		const auto guard = _alive;
		const auto epoch = _dialogsEpoch;
		_drafts->discardAttachment(_accountId, chatForPeerUser(userId), file, [=](bool removed) {
			if (guard.expired()) return;
			if (!removed) reportError(u"Attachment removal was not confirmed. Review the saved draft before trying again."_q);
			if (epoch == _dialogsEpoch && done) done(removed);
			ComposerRevision = ComposerRevision.current() + 1;
		});
		ComposerRevision = ComposerRevision.current() + 1;
	}

	QString draftAttachmentName(int userId) const {
		return _drafts->attachmentName(_accountId, chatForPeerUser(userId));
	}

	void start() {
		Core::App().notifications().resetSession(_session);
		noticeSavedReplies();
		const auto guard = _alive;
		_profileActivity->refreshProfiles();
		_rpc->setEventHandler([=](QJsonObject event) {
			if (!guard.expired() && HasError(event)) {
				_connectivity = 1000;
				ComposerRevision = ComposerRevision.current() + 1;
				reportError(u"Messaging stopped. Restart Deltagram to reconnect."_q);
			}
		});
		call(
			u"list_transports"_q,
			{ _accountId },
			[=](QJsonObject reply) {
				if (!guard.expired() && !HasError(reply)) {
					const auto transports = reply.value(u"result"_q).toArray();
					GlobalSelfAddress = transports.isEmpty()
						? QString()
						: transports.first().toObject().value(u"addr"_q).toString();
				}
			});
		ensureSelfChat();
		loadDialogs();
		loadSelfAvatar();
		loadSelfBio();
		refreshConnectivity();
		refreshCachedProfiles();
		pump();
		if (qEnvironmentVariableIsSet("DELTAGRAM_PERF_BENCH")) {
			startPerfBench();
		}
	}

	struct PerfBenchState {
		QElapsedTimer phaseTimer;
		QElapsedTimer tickTimer;
		QTimer *heartbeat = nullptr;
		int phase = 0; // 0=open, 1..4=switches, 5=typing, 6=live
		int stalls16 = 0;
		int stalls50 = 0;
		qint64 maxStallMs = 0;
		qint64 totalStallMs = 0;
		int typingStep = 0;
		int liveReceived = 0;
		int liveTargetChat = 0;
		QJsonObject report;
	};
	std::unique_ptr<PerfBenchState> _perfBench;

	void resetPerfStalls() {
		if (!_perfBench) return;
		_perfBench->stalls16 = 0;
		_perfBench->stalls50 = 0;
		_perfBench->maxStallMs = 0;
		_perfBench->totalStallMs = 0;
		_perfBench->phaseTimer.restart();
		_perfBench->tickTimer.restart();
	}

	QJsonObject snapshotPerf(const QString &name) {
		return QJsonObject{
			{ u"phase"_q, name },
			{ u"elapsed_ms"_q, double(_perfBench->phaseTimer.nsecsElapsed()) / 1e6 },
			{ u"stalls_over_16ms"_q, _perfBench->stalls16 },
			{ u"stalls_over_50ms"_q, _perfBench->stalls50 },
			{ u"max_stall_ms"_q, double(_perfBench->maxStallMs) },
			{ u"total_stall_ms"_q, double(_perfBench->totalStallMs) },
		};
	}

	void startPerfBench() {
		_perfBench = std::make_unique<PerfBenchState>();
		_perfBench->liveTargetChat = qEnvironmentVariableIntValue("DELTAGRAM_PERF_CHAT");
		_perfBench->heartbeat = new QTimer(QCoreApplication::instance());
		_perfBench->heartbeat->setInterval(10);
		QObject::connect(_perfBench->heartbeat, &QTimer::timeout, QCoreApplication::instance(), [=] {
			if (!_perfBench) return;
			const auto dt = _perfBench->tickTimer.restart();
			const auto stall = dt - 10;
			if (stall > 16) {
				++_perfBench->stalls16;
				_perfBench->totalStallMs += stall;
			}
			if (stall > 50) {
				++_perfBench->stalls50;
			}
			if (stall > _perfBench->maxStallMs) {
				_perfBench->maxStallMs = stall;
			}
		});
		resetPerfStalls();
		_perfBench->heartbeat->start();
	}

	void onPerfFinishItems(int entryCount, bool isFullComplete) {
		if (!_perfBench) return;
		const auto p = _perfBench->phase;
		if (p == 0) {
			if (!_perfBench->report.contains(u"open_account_1_first_paint"_q) && entryCount >= 20) {
				auto snap = snapshotPerf(u"open_account_1_first_paint"_q);
				snap.insert(u"entries"_q, entryCount);
				_perfBench->report.insert(u"open_account_1_first_paint"_q, snap);
			}
			if (isFullComplete) {
				auto snap = snapshotPerf(u"open_account_1"_q);
				snap.insert(u"entries"_q, int(_knownListedChats.size()));
				_perfBench->report.insert(u"open_account_1"_q, snap);
				_perfBench->phase = 1;
				advancePerfSwitch();
			}
		} else if (p >= 1 && p <= 4) {
			const auto fpKey = u"switch_%1_first_paint"_q.arg(p);
			if (!_perfBench->report.contains(fpKey) && entryCount >= 20) {
				auto snap = snapshotPerf(fpKey);
				snap.insert(u"entries"_q, entryCount);
				_perfBench->report.insert(fpKey, snap);
			}
			if (isFullComplete) {
				const auto key = u"switch_%1"_q.arg(p);
				auto snap = snapshotPerf(key);
				snap.insert(u"entries"_q, int(_knownListedChats.size()));
				_perfBench->report.insert(key, snap);
				_perfBench->phase = p + 1;
				if (_perfBench->phase <= 4) {
					advancePerfSwitch();
				} else {
					startPerfTyping();
				}
			}
		}
	}

	void advancePerfSwitch() {
		static constexpr int kTargets[] = { 0, 2, 3, 4, 1 };
		const auto target = kTargets[_perfBench->phase];
		QTimer::singleShot(100, QCoreApplication::instance(), [=] {
			if (!_perfBench) return;
			resetPerfStalls();
			switchProfile(target, [=](QString) {});
		});
	}

	void startPerfTyping() {
		const auto chatId = _perfBench->liveTargetChat > 0 ? _perfBench->liveTargetChat : 12;
		const auto userId = peerUserForChat(chatId);
		QTimer::singleShot(300, QCoreApplication::instance(), [=] {
			if (!_perfBench) return;
			resetPerfStalls();
			_perfBench->typingStep = 0;
			auto *typeTimer = new QTimer(QCoreApplication::instance());
			typeTimer->setInterval(50);
			QObject::connect(typeTimer, &QTimer::timeout, QCoreApplication::instance(), [=] {
				if (!_perfBench) {
					typeTimer->stop();
					typeTimer->deleteLater();
					return;
				}
				++_perfBench->typingStep;
				const auto text = u"Typing benchmark message step %1 "_q.arg(_perfBench->typingStep)
					+ QString(_perfBench->typingStep, QLatin1Char('a'));
				saveDraft(userId, text, 0);
				if (_perfBench->typingStep >= 40) {
					typeTimer->stop();
					typeTimer->deleteLater();
					QTimer::singleShot(400, QCoreApplication::instance(), [=] {
						if (!_perfBench) return;
						_perfBench->report.insert(u"typing_40_keys"_q, snapshotPerf(u"typing_40_keys"_q));
						saveDraft(userId, QString(), 0);
						startPerfLiveBurst();
					});
				}
			});
			typeTimer->start();
		});
	}

	void startPerfLiveBurst() {
		_perfBench->phase = 6;
		_perfBench->liveReceived = 0;
		resetPerfStalls();
		const auto readyFile = qEnvironmentVariable("DELTAGRAM_PERF_READY_FILE");
		if (!readyFile.isEmpty()) {
			QFile f(readyFile);
			if (f.open(QIODevice::WriteOnly)) {
				f.write("READY\n");
			}
		}
		QTimer::singleShot(8000, QCoreApplication::instance(), [=] {
			finishPerfBench();
		});
	}

	void onPerfIncomingMsg(int chatId) {
		if (!_perfBench || _perfBench->phase != 6) return;
		if (_perfBench->liveTargetChat > 0 && chatId != _perfBench->liveTargetChat) return;
		++_perfBench->liveReceived;
		if (_perfBench->liveReceived >= 10) {
			QTimer::singleShot(500, QCoreApplication::instance(), [=] {
				finishPerfBench();
			});
		}
	}

	void finishPerfBench() {
		if (!_perfBench) return;
		if (_perfBench->heartbeat) {
			_perfBench->heartbeat->stop();
		}
		auto liveSnap = snapshotPerf(u"live_10_msgs"_q);
		liveSnap.insert(u"received"_q, _perfBench->liveReceived);
		_perfBench->report.insert(u"live_10_msgs"_q, liveSnap);
		const auto outFile = qEnvironmentVariable("DELTAGRAM_PERF_OUT");
		const auto bytes = QJsonDocument(_perfBench->report).toJson(QJsonDocument::Indented);
		if (!outFile.isEmpty()) {
			QFile f(outFile);
			if (f.open(QIODevice::WriteOnly)) {
				f.write(bytes);
			}
		}
		fprintf(stderr, "PERF_BENCH_RESULT: %s\n", bytes.constData());
		fflush(stderr);
		_perfBench.reset();
		QCoreApplication::quit();
	}

	void loadSelfAvatar() {
		const auto guard = _alive;
		const auto accountId = _accountId;
		const auto revision = ++_selfAvatarRevision;
		call(
			u"get_account_info"_q,
			{ accountId },
			[=](QJsonObject reply) {
				if (guard.expired() || accountId != _accountId
					|| revision != _selfAvatarRevision || HasError(reply)) {
					return;
				}
				GlobalSelfAvatarColor = QColor(reply.value(u"result"_q)
					.toObject().value(u"color"_q).toString());
				_session->changes().peerUpdated(
					_session->user(), Data::PeerUpdate::Flag::Photo);
			});
		call(
			u"get_config"_q,
			{ accountId, u"selfavatar"_q },
			[=](QJsonObject reply) {
				if (guard.expired() || accountId != _accountId
					|| revision != _selfAvatarRevision || HasError(reply)) {
					return;
				}
				const auto path = reply.value(u"result"_q).toString();
				_selfAvatar = path;
				showSelfAvatar();
			});
	}

	void loadSelfBio() {
		const auto guard = _alive;
		const auto accountId = _accountId;
		const auto epoch = _dialogsEpoch;
		call(
			u"get_config"_q,
			{ accountId, u"selfstatus"_q },
			[=](QJsonObject reply) {
				if (guard.expired() || accountId != _accountId
					|| epoch != _dialogsEpoch || HasError(reply)) {
					return;
				}
				_session->user()->setAbout(
					reply.value(u"result"_q).toString().trimmed());
			});
	}

	void showSelfAvatar() {
		_session->data().processUsers(MTP_vector<MTPUser>(
			QVector<MTPUser>{ selfUser() }));
		_session->changes().peerUpdated(
			_session->user(), Data::PeerUpdate::Flag::Photo);
	}

	void refreshConnectivity() {
		const auto guard = _alive;
		const auto account = _accountId;
		call(
			u"get_connectivity"_q,
			{ account },
			[=](QJsonObject reply) {
				if (guard.expired() || account != _accountId || HasError(reply)) {
					return;
				}
				_connectivity = reply.value(u"result"_q).toInt();
			});
	}

	rpl::producer<int> connectivity() const {
		return _connectivity.value();
	}

	void fetchUrl(const QString &url, Fn<void(QByteArray, QString)> done) {
		const auto guard = _alive;
		call(
			u"get_http_response"_q,
			{ _accountId, url },
			[=](QJsonObject reply) {
				if (guard.expired()) {
					return;
				}
				if (HasError(reply)) {
					done(QByteArray(), ErrorText(reply));
					return;
				}
				auto encoded = reply.value(u"result"_q).toObject().value(u"blob"_q).toString().toLatin1();
				while (encoded.size() % 4) {
					encoded.append('=');
				}
				done(QByteArray::fromBase64(encoded), QString());
			});
	}

	void fetchConnectivityHtml(Fn<void(QString)> done) {
		const auto guard = _alive;
		call(
			u"get_connectivity_html"_q,
			{ _accountId },
			[=](QJsonObject reply) {
				if (guard.expired()) {
					return;
				}
				done(HasError(reply)
					? QString()
					: reply.value(u"result"_q).toString());
			});
	}

	void downloadMessage(int messageId) {
		if (_deletedMessages.contains(messageId)) return;
		const auto chatId = CoreMessages.value(messageId).value(u"chatId"_q).toInt();
		DownloadCoreMessage(_rpc, _accountScope, _accountId, messageId,
			[=](QString error) {
				if (!error.isEmpty()) reportError(error);
				if (_rpc->running() && chatId > 0) addIncoming(chatId, messageId);
			});
	}

	void markDeleted(int messageId) {
		_deletedMessages.insert(messageId);
		const auto photoId = MessageMediaId(messageId);
		PhotoFiles.remove(photoId);
		PhotoImages.remove(photoId);
	}

	[[nodiscard]] MTPMessage buildMessageFromJson(
			int userId,
			const QJsonObject &data) {
		const auto built = MessageFromJson(userId, data);
		if (built.type() == mtpc_message || IsWebxdcInfo(data)) {
			const auto msgId = data.value(u"id"_q).toInt();
			if (msgId > 0) {
				if (const auto existing = _session->data().message(
						peerFromUser(UserId(userId)),
						MsgId(msgId))) {
					if (built.type() == mtpc_message) {
						existing->updateReactions(built.c_message().vreactions());
						_session->data().updateExistingMessage(built.c_message());
					}
					ApplyMessageData(existing);
				}
			}
		}
		return built;
	}

	void requestMessageData(int userId, int messageId, Fn<void()> done) {
		const auto asked = _messageChanges.now();
		ReadVisibleMessage(_rpc, _accountScope,
			_accountId, userId ? chatForPeerUser(userId) : 0,
			messageId, [=](QJsonObject message) {
				if (!message.isEmpty() && !_deletedMessages.contains(messageId)) {
					const auto chatId = message.value(u"chatId"_q).toInt();
					const auto peerUser = peerUserForChat(chatId);
					// Existing items must not generate incoming notifications.
					_session->data().processMessages(
						QVector<MTPMessage>{ buildMessageFromJson(peerUser, message) },
						NewMessageType::Existing);
					if (_messageChanges.changedSince(messageId, asked)) {
						addIncoming(chatId, messageId);
					}
				}
				if (done) done();
			});
	}

	void fetchMessage(int msgId, Fn<void(QJsonObject)> done) {
		const auto guard = _alive;
		const auto epoch = _dialogsEpoch;
		const auto accountId = _accountId;
		const auto unavailable = [=] {
			done(QJsonObject{{ u"error"_q, u"Message no longer available"_q }});
		};
		call(
			u"get_message"_q,
			{ accountId, msgId },
			[=](QJsonObject one) {
				if (guard.expired()) {
					return;
				}
				if (epoch != _dialogsEpoch || _deletedMessages.contains(msgId)) {
					unavailable();
					return;
				}
				const auto data = one.value(u"result"_q).toObject();
				const auto chatId = data.value(u"chatId"_q).toInt();
				if (!HasError(one) && !data.value(u"isInfo"_q).toBool()
					&& (ChannelInfos.value(chatId).value(u"chatType"_q).toString() == u"OutBroadcast"_q
						|| (data.value(u"fromId"_q).toInt() == 1
							&& data.value(u"state"_q).toInt() >= 26))) {
					call(u"get_message_read_receipt_count"_q, { accountId, msgId }, [=](QJsonObject count) {
						if (guard.expired() || epoch != _dialogsEpoch) return;
						if (_deletedMessages.contains(msgId)) {
							unavailable();
							return;
						}
						if (!HasError(count)) {
							CoreReadReceipts.insert(msgId, count.value(u"result"_q).toInt());
							if (ChannelInfos.value(chatId).value(u"chatType"_q).toString() == u"OutBroadcast"_q) {
								ChannelViews.insert(msgId, count.value(u"result"_q).toInt());
							}
						}
						done(one);
						// Refresh after the callback has applied Core's new state.
						if (const auto item = _session->data().message(
								peerFromUser(UserId(peerUserForChat(chatId))), MsgId(msgId))) {
							_session->data().notifyItemDataChange(item);
							_session->data().requestItemViewRefresh(item);
							item->history()->updateChatListEntry();
						}
					});
				} else {
					done(one);
				}
			});
	}

	void answer(
			not_null<MTP::Instance*> instance,
			mtpRequestId requestId,
			const mtpBuffer &request) {
		auto reader = WordReader(request);
		const auto type = reader.u32();
		switch (type) {
		case mtpc_messages_getHistory:
			return answerHistory(instance, requestId, reader);
		case mtpc_messages_sendMessage:
			return answerSend(instance, requestId, reader);
		case mtpc_messages_readHistory:
			return answerRead(instance, requestId, reader);
		case mtpc_upload_getFile:
			return answerFile(instance, requestId, reader);
		case mtpc_messages_search:
			return answerSearch(instance, requestId, reader, false);
		case mtpc_messages_searchGlobal:
			return answerSearch(instance, requestId, reader, true);
		case mtpc_contacts_search:
			return answerContacts(instance, requestId, reader);
		case mtpc_messages_deleteMessages:
			return answerDelete(instance, requestId, reader);
		case mtpc_messages_getMessageReactionsList:
			return answerMessageReactionsList(instance, requestId, reader);
		}
		fail(instance, requestId, u"DELTA_NOT_SUPPORTED"_q);
	}

	void answerMessageReactionsList(
			not_null<MTP::Instance*> instance,
			mtpRequestId requestId,
			WordReader &reader) {
		const auto flags = reader.u32();
		[[maybe_unused]] const auto peerUser = ReadInputPeerUser(reader);
		const auto msgId = reader.i32();
		auto filterEmoji = QString();
		auto unsupportedFilter = false;
		if (flags & 1) {
			const auto reactionType = reader.u32();
			if (reactionType == mtpc_reactionEmoji) {
				filterEmoji = reader.string();
			} else if (reactionType == mtpc_reactionCustomEmoji) {
				[[maybe_unused]] const auto docId = reader.i64();
				unsupportedFilter = true;
			} else if (reactionType == mtpc_reactionPaid) {
				unsupportedFilter = true;
			} else if (reactionType != mtpc_reactionEmpty) {
				return fail(instance, requestId, u"DELTA_BAD_REQUEST"_q);
			}
		}
		const auto offset = (flags & 2) ? reader.string() : QString();
		const auto limit = reader.i32();
		if (!reader.ok() || msgId <= 0) {
			return fail(instance, requestId, u"DELTA_BAD_REQUEST"_q);
		}
		const auto replyEmpty = [=] {
			const auto boxed = MTPmessages_MessageReactionsList(
				MTP_messages_messageReactionsList(
					MTP_flags(MTPDmessages_messageReactionsList::Flags(0)),
					MTP_int(0),
					MTP_vector<MTPMessagePeerReaction>(),
					MTP_vector<MTPChat>(),
					MTP_vector<MTPUser>(),
					MTPstring()));
			this->reply(instance, requestId, [=](mtpBuffer &to) {
				boxed.write(to);
			});
		};
		if (unsupportedFilter) {
			return replyEmpty();
		}
		const auto guard = _alive;
		const auto epoch = _dialogsEpoch;
		const auto accountId = _accountId;
		call(
			u"get_message_reactions"_q,
			{ accountId, msgId },
			[=](QJsonObject reply) {
				if (guard.expired()) {
					return;
				}
				if (epoch != _dialogsEpoch) {
					return fail(instance, requestId, u"DELTA_ACCOUNT_CHANGED"_q);
				}
				if (HasError(reply) || !reply.value(u"result"_q).isObject()) {
					return replyEmpty();
				}
				struct Entry {
					int contactId = 0;
					QString emoji;
				};
				auto entries = std::vector<Entry>();
				const auto byContact = reply.value(u"result"_q).toObject()
					.value(u"reactionsByContact"_q).toObject();
				for (auto i = byContact.constBegin(); i != byContact.constEnd(); ++i) {
					auto ok = false;
					const auto cid = i.key().toInt(&ok);
					if (!ok || cid <= 0) {
						continue;
					}
					for (const auto &value : i.value().toArray()) {
						const auto emoji = value.toString();
						if (emoji.isEmpty()) {
							continue;
						}
						if (!filterEmoji.isEmpty() && emoji != filterEmoji) {
							continue;
						}
						entries.push_back({ cid, emoji });
					}
				}
				std::sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
					const auto aSelf = (a.contactId == 1);
					const auto bSelf = (b.contactId == 1);
					if (aSelf != bSelf) {
						return aSelf;
					}
					if (a.contactId != b.contactId) {
						return a.contactId < b.contactId;
					}
					return a.emoji < b.emoji;
				});
				const auto totalCount = int(entries.size());
				if (totalCount == 0) {
					return replyEmpty();
				}
				auto offsetOk = false;
				const auto parsedOffset = offset.toInt(&offsetOk);
				const auto start = std::clamp(
					offsetOk ? parsedOffset : 0,
					0,
					totalCount);
				const auto pageLimit = (limit > 0) ? limit : 50;
				const auto end = std::min(totalCount, start + pageLimit);
				const auto nextOffset = (end < totalCount)
					? QString::number(end)
					: QString();

				auto slice = std::vector<Entry>(
					entries.begin() + start,
					entries.begin() + end);
				auto contactIds = QJsonArray();
				auto seenContacts = QSet<int>();
				for (const auto &entry : slice) {
					if (entry.contactId > 1 && !seenContacts.contains(entry.contactId)) {
						seenContacts.insert(entry.contactId);
						contactIds.append(entry.contactId);
					}
				}

				const auto finish = [=](const QJsonObject &contactsMap) {
					auto users = QVector<MTPUser>();
					auto seenUsers = QSet<uint64>();
					auto reactions = QVector<MTPMessagePeerReaction>();
					reactions.reserve(int(slice.size()));
					for (const auto &entry : slice) {
						const auto isSelf = (entry.contactId == 1);
						const auto userId = isSelf
							? uint64(kSelfUserId)
							: (kContactUserIdBase + uint64(entry.contactId));
						if (!seenUsers.contains(userId)) {
							seenUsers.insert(userId);
							if (isSelf) {
								users.push_back(selfUser());
							} else {
								const auto c = contactsMap.value(
									QString::number(entry.contactId)).toObject();
								auto name = c.value(u"displayName"_q).toString().trimmed();
								const auto addr = c.value(u"address"_q).toString().trimmed();
								if (name.isEmpty()) name = addr;
								if (name.isEmpty()) name = u"Unknown"_q;
								ContactRow row;
								row.id = entry.contactId;
								row.name = name;
								row.address = addr;
								row.avatar = c.value(u"profileImage"_q).toString();
								row.lastSeen = c.value(u"lastSeen"_q).toVariant().toLongLong();
								SenderContacts.insert(userId, row);
								users.push_back(MakeUser(userId, name, false, row.avatar));
							}
						}
						const auto reactionFlags = isSelf
							? MTPDmessagePeerReaction::Flag::f_my
							: MTPDmessagePeerReaction::Flags(0);
						reactions.push_back(MTP_messagePeerReaction(
							MTP_flags(reactionFlags),
							MTP_peerUser(MTP_long(userId)),
							MTP_int(0),
							MTP_reactionEmoji(MTP_string(entry.emoji))));
					}
					using ListFlag = MTPDmessages_messageReactionsList::Flag;
					const auto boxed = MTPmessages_MessageReactionsList(
						MTP_messages_messageReactionsList(
							MTP_flags(nextOffset.isEmpty()
								? MTPDmessages_messageReactionsList::Flags(0)
								: ListFlag::f_next_offset),
							MTP_int(totalCount),
							MTP_vector<MTPMessagePeerReaction>(reactions),
							MTP_vector<MTPChat>(),
							MTP_vector<MTPUser>(users),
							nextOffset.isEmpty()
								? MTPstring()
								: MTP_string(nextOffset)));
					this->reply(instance, requestId, [=](mtpBuffer &to) {
						boxed.write(to);
					});
				};

				if (contactIds.isEmpty()) {
					return finish(QJsonObject());
				}
				call(
					u"get_contacts_by_ids"_q,
					{ accountId, contactIds },
					[=](QJsonObject contactsReply) {
						if (guard.expired()) {
							return;
						}
						if (epoch != _dialogsEpoch) {
							return fail(instance, requestId, u"DELTA_ACCOUNT_CHANGED"_q);
						}
						finish(HasError(contactsReply)
							? QJsonObject()
							: contactsReply.value(u"result"_q).toObject());
					});
			});
	}

	void answerDelete(
			not_null<MTP::Instance*> instance,
			mtpRequestId requestId,
			WordReader &reader) {
		const auto flags = reader.u32();
		const auto revoke = (flags & 1) != 0;
		auto count = reader.i32();
		if (uint32(count) == mtpc_vector) {
			count = reader.i32();
		}
		if (count < 0 || count > 1000) {
			return fail(instance, requestId, u"DELTA_BAD_REQUEST"_q);
		}
		auto ids = QJsonArray();
		for (auto i = 0; i < count; ++i) {
			ids.append(reader.i32());
		}
		if (!reader.ok()) {
			return fail(instance, requestId, u"DELTA_BAD_REQUEST"_q);
		}
		DeleteCoreMessages(_rpc, _accountScope, _accountId, ids, revoke,
			[=](QString error) {
				if (!error.isEmpty()) {
					reportError(error);
					return fail(instance, requestId, u"DELTA_DELETE_FAILED"_q);
				}
				for (const auto &id : ids) markDeleted(id.toInt());
				_reload.start();
				const auto boxed = MTPmessages_AffectedMessages(
					MTP_messages_affectedMessages(MTP_int(0), MTP_int(0)));
				reply(instance, requestId, [=](mtpBuffer &to) {
					boxed.write(to);
				});
			});
	}

	void sendText(
			int userId,
			const QString &text,
			int quotedId,
			Fn<void(int, QString)> done) {
		const auto guard = _alive;
		const auto accountId = _accountId;
		const auto epoch = _dialogsEpoch;
		confirmOutgoing(userId, [=](int chatId, QString error) {
			if (guard.expired()) {
				return;
			}
			if (!error.isEmpty() || chatId <= 0) {
				done(0, error.isEmpty() ? kCoreSendUnknown : error);
				return;
			}
			QJsonObject data;
			data.insert(u"text"_q, text);
			if (quotedId > 0) {
				data.insert(u"quotedMessageId"_q, quotedId);
			}
			_rpc->call(
				u"send_msg"_q,
				{ accountId, chatId, data },
				[=](QJsonObject result) {
					if (guard.expired()) {
						return;
					}
					if (epoch != _dialogsEpoch) {
						// The view callback belongs to the old profile, but rejected
						// text still belongs in that profile's Core draft.
						if (HasError(result) || result.value(u"result"_q).toInt() <= 0) {
							_drafts->recoverText(accountId, chatId, text, quotedId,
								[=](ComposeDraft recovered) {
									if (guard.expired() || accountId != _accountId) return;
									const auto peerId = peerFromUser(UserId(userId));
									const auto history = _session->data().historyLoaded(peerId);
									if (!history) return;
									auto draft = Data::Draft(
										TextWithTags{ recovered.text },
										FullReplyTo{ .messageId = recovered.quotedMessageId > 0
											? FullMsgId(peerId, MsgId(recovered.quotedMessageId)) : FullMsgId() },
										SuggestOptions(), MessageCursor(), Data::WebPageDraft());
									history->createCloudDraft({}, {}, &draft);
									history->applyCloudDraft({}, {});
								});
							reportError(u"An earlier message could not be sent. Check the sending profile's draft."_q);
						}
						return;
					}
					if (HasError(result)) {
						done(0, ErrorText(result));
						return;
					}
					const auto id = result.value(u"result"_q).toInt();
					if (!_deletedMessages.contains(id) && !CoreMessages.contains(id)) {
						CoreMessages.insert(id, QJsonObject{{ u"state"_q, 20 }});
					}
					done(id, QString());
					if (!_deletedMessages.contains(id)) {
						addIncoming(chatId, id);
					}
				});
		});
	}

	void sendFile(
			int userId,
			const QString &path,
			const QString &caption,
			const QString &viewType,
			int quotedId,
			Fn<void(int, QString)> done,
			const QString &filename = {}) {
		const auto guard = _alive;
		confirmOutgoing(userId, [=](int chatId, QString error) {
			if (guard.expired()) {
				return;
			}
			if (!error.isEmpty() || chatId <= 0) {
				done(0, error.isEmpty() ? kCoreSendUnknown : error);
				return;
			}
			QJsonObject data;
			if (!caption.isEmpty()) {
				data.insert(u"text"_q, caption);
			}
			if (quotedId > 0) {
				data.insert(u"quotedMessageId"_q, quotedId);
			}
			data.insert(u"file"_q, path);
			if (!filename.isEmpty()) data.insert(u"filename"_q, filename);
			if (!viewType.isEmpty()) {
				data.insert(u"viewtype"_q, viewType);
			}
			call(
				u"send_msg"_q,
				{ _accountId, chatId, data },
				[=](QJsonObject result) {
					if (guard.expired()) {
						return;
					}
					if (HasError(result)) {
						done(0, ErrorText(result));
						return;
					}
					const auto id = result.value(u"result"_q).toInt();
					if (!_deletedMessages.contains(id) && !CoreMessages.contains(id)) {
						CoreMessages.insert(id, QJsonObject{{ u"state"_q, 20 }});
					}
					done(id, QString());
					if (!_deletedMessages.contains(id)) {
						addIncoming(chatId, id);
					}
				});
		});
	}

	void sendReaction(int messageId, const QJsonArray &reactions) {
		if (messageId <= 0 || IsClientMsgId(MsgId(messageId))) {
			return;
		}
		const auto guard = _alive;
		call(
			u"send_reaction"_q,
			{ _accountId, messageId, reactions },
			[=](QJsonObject reply) {
				if (guard.expired()) {
					return;
				}
				if (HasError(reply)) reportError(ErrorText(reply));
				const auto chatId = CoreMessages.value(messageId).value(u"chatId"_q).toInt();
				if (chatId > 0 && _rpc->running()) addIncoming(chatId, messageId);
			});
	}

	Fn<void()> startSecondDevice(
			Fn<void(QString, QString)> ready,
			Fn<void(QString)> finished) {
		const auto guard = _alive;
		const auto account = _accountScope.guard();
		return _backups->start(_accountId,
			[=](QString svg, QString error) {
				if (!guard.expired() && account() && ready) {
					ready(std::move(svg), std::move(error));
				}
			},
			[=](QString error) {
				if (!guard.expired() && account() && finished) {
					finished(std::move(error));
				}
			});
	}

	void listTransports(Fn<void(QJsonArray, QString)> done) {
		const auto guard = _alive;
		call(
			u"list_transports"_q,
			{ _accountId },
			[=](QJsonObject reply) {
				if (guard.expired()) {
					return;
				}
				done(
					HasError(reply) ? QJsonArray() : reply.value(u"result"_q).toArray(),
					HasError(reply) ? ErrorText(reply) : QString());
			});
	}

	void updateTransport(const QJsonObject &transport, Fn<void(QString)> done) {
		const auto guard = _alive;
		call(
			u"add_or_update_transport"_q,
			{ _accountId, transport },
			[=](QJsonObject reply) {
				if (!guard.expired() && done) {
					done(HasError(reply) ? ErrorText(reply) : QString());
				}
			});
	}

	void deleteTransport(const QString &addr, Fn<void(QString)> done) {
		const auto guard = _alive;
		call(
			u"delete_transport"_q,
			{ _accountId, addr },
			[=](QJsonObject reply) {
				if (!guard.expired() && done) {
					done(HasError(reply) ? ErrorText(reply) : QString());
				}
			});
	}

	void setChatArchived(
			bool self,
			int userId,
			bool archived,
			Fn<void(QString)> done) {
		const auto guard = _alive;
		const auto id = self ? kSelfUserId : userId;
		call(
			u"set_chat_visibility"_q,
			{
				_accountId,
				chatForPeerUser(id),
				archived ? u"Archived"_q : u"Normal"_q,
			},
			[=](QJsonObject reply) {
				if (!guard.expired() && done) {
					done(HasError(reply) ? ErrorText(reply) : QString());
				}
			});
	}

	void setChatPinned(
			bool self,
			int userId,
			bool pinned,
			Fn<void(QString)> done) {
		const auto guard = _alive;
		const auto id = self ? kSelfUserId : userId;
		call(
			u"set_chat_visibility"_q,
			{
				_accountId,
				chatForPeerUser(id),
				pinned ? u"Pinned"_q : u"Normal"_q,
			},
			[=](QJsonObject reply) {
				if (!guard.expired() && done) {
					done(HasError(reply) ? ErrorText(reply) : QString());
				}
			});
	}

	void editMessageText(int messageId, const QString &text, Fn<void(QString)> done) {
		const auto guard = _alive;
		call(
			u"send_edit_request"_q,
			{ _accountId, messageId, text },
			[=](QJsonObject reply) {
				if (guard.expired()) {
					return;
				}
				const auto failed = HasError(reply);
				if (done) {
					done(failed ? ErrorText(reply) : QString());
				}
				const auto chatId = CoreMessages.value(messageId)
					.value(u"chatId"_q).toInt();
				if (!failed && chatId > 0) {
					// A later edit may have been answered before this one.
					_messageChanges.changed(messageId);
					addIncoming(chatId, messageId);
				}
			});
	}

	void addTransportFromQr(const QString &qr, Fn<void(QString)> done) {
		const auto guard = _alive;
		call(
			u"add_transport_from_qr"_q,
			{ _accountId, qr },
			[=](QJsonObject reply) {
				if (!guard.expired() && done) {
					done(HasError(reply) ? ErrorText(reply) : QString());
				}
			});
	}

	void setSelfAvatar(const QString &path, Fn<void(QString)> done) {
		const auto guard = _alive;
		const auto accountId = _accountId;
		const auto epoch = _dialogsEpoch;
		++_selfAvatarRevision;
		call(
			u"set_config"_q,
			{ accountId, u"selfavatar"_q, path },
			[=](QJsonObject saved) {
				if (guard.expired()) {
					return;
				}
				if (HasError(saved)) {
					done(ErrorText(saved));
					return;
				}
				call(
					u"get_config"_q,
					{ accountId, u"selfavatar"_q },
					[=](QJsonObject reply) {
						if (guard.expired()) {
							return;
						}
						if (HasError(reply)) {
							done(ErrorText(reply));
							return;
						}
						const auto savedPath = reply.value(u"result"_q).toString();
						if (!path.isEmpty() && (savedPath.isEmpty()
							|| Images::Read({ .path = savedPath }).image.isNull())) {
							done(u"The saved profile photo could not be loaded."_q);
							return;
						}
						if (accountId == _accountId && epoch == _dialogsEpoch) {
							_selfAvatar = savedPath;
							showSelfAvatar();
						}
						refreshCachedProfiles();
						done(QString());
					});
			});
	}

	void findMessageIds(
			int userId,
			const QString &query,
			Fn<void(QVector<int>, QString)> done) {
		const auto chat = userId
			? QJsonValue(chatForPeerUser(userId))
			: QJsonValue(QJsonValue::Null);
		const auto guard = _alive;
		call(
			u"search_messages"_q,
			{ _accountId, query, chat },
			[=](QJsonObject reply) {
				if (guard.expired()) {
					return;
				}
				if (HasError(reply)) {
					done({}, ErrorText(reply));
					return;
				}
				if (!reply.value(u"result"_q).isArray()) {
					done({}, u"Core returned invalid search results."_q);
					return;
				}
				auto ids = QVector<int>();
				for (const auto &value : reply.value(u"result"_q).toArray()) {
					const auto id = value.toInt();
					if (!value.isDouble() || id <= 0 || value.toDouble() != id) {
						done({}, u"Core returned invalid search results."_q);
						return;
					}
					ids.push_back(id);
				}
				done(std::move(ids), {});
			});
	}

	void loadSearchResults(
			const QVector<int> &ids,
			Fn<void(QVector<MTPMessage>, QVector<MTPUser>, QString)> done) {
		// Keep legacy callers bounded too; widgets normally ask for one page.
		struct State {
			int offset = 0;
			QVector<MTPMessage> messages;
			QVector<MTPUser> users;
		};
		const auto state = std::make_shared<State>();
		const auto next = std::make_shared<Fn<void()>>();
		const auto weakNext = std::weak_ptr<Fn<void()>>(next);
		const auto guard = _alive;
		const auto epoch = _dialogsEpoch;
		const auto accountId = _accountId;
		const auto accountValid = _accountScope.guard();
		*next = [=] {
			if (guard.expired()
				|| !accountValid()
				|| epoch != _dialogsEpoch
				|| accountId != _accountId) {
				return;
			}
			if (state->offset >= ids.size()) {
				done(std::move(state->messages), std::move(state->users), {});
				return;
			}
			const auto page = ids.mid(state->offset, 50);
			state->offset += page.size();
			const auto continuation = weakNext.lock();
			loadSearchHits(0, std::vector<int>(page.begin(), page.end()), [=](
					QVector<MTPMessage> messages,
					QVector<MTPUser> users,
					QString error) {
				if (guard.expired()
					|| !accountValid()
					|| epoch != _dialogsEpoch
					|| accountId != _accountId) {
					return;
				}
				if (!error.isEmpty()) {
					done({}, {}, error);
					return;
				}
				state->messages += messages;
				state->users += users;
				if (continuation) {
					(*continuation)();
				}
			});
		};
		(*next)();
	}

	void searchMessages(
			int userId,
			const QString &query,
			Fn<void(QVector<MTPMessage>, QVector<MTPUser>, QString)> done) {
		findMessageIds(userId, query, [=](QVector<int> ids, QString error) {
			if (!error.isEmpty()) {
				done({}, {}, error);
				return;
			}
			loadSearchResults(ids, std::move(done));
		});
	}

	void loadInviteQr(
			Fn<void(QString, QString, QString, QString)> done) {
		const auto guard = _alive;
		call(
			u"get_chat_securejoin_qr_code"_q,
			{ _accountId, QJsonValue::Null },
			[=](QJsonObject reply) {
				if (guard.expired()) {
					return;
				}
				if (HasError(reply)) {
					done(_selfName, QString(), QString(), ErrorText(reply));
					return;
				}
				const auto text = reply.value(u"result"_q).toString();
				call(
					u"create_qr_svg"_q,
					{ text },
					[=](QJsonObject svg) {
						if (guard.expired()) {
							return;
						}
						if (HasError(svg)) {
							done(_selfName, text, QString(), ErrorText(svg));
							return;
						}
						done(
							_selfName,
							text,
							svg.value(u"result"_q).toString(),
							QString());
					});
			});
	}

	void removeProfile(int accountId, Fn<void(QString)> done) {
		const auto removal = AcquireBackupProfileRemoval(BackupExportStateFor(_rpc.get()));
		if (!removal) {
			if (done) done(u"A backup export or profile deletion is already in progress."_q);
			return;
		}
		const auto finish = [removal, done = std::move(done)](QString error) {
			removal->release();
			if (done) done(std::move(error));
		};
		const auto guard = _alive;
		listProfiles([=](QJsonArray accounts) {
			if (guard.expired()) {
				return;
			}
			auto ids = QVector<int>();
			for (const auto &value : accounts) {
				ids.push_back(value.toObject().value(u"id"_q).toInt());
			}
			if (ids.size() < 2) {
				finish(u"Keep at least one profile."_q);
				return;
			}
			auto next = ids.front();
			if (next == accountId) {
				next = ids[1];
			}
			const auto wasCurrent = (accountId == _accountId);
			const auto remove = [=] {
				call(
					u"remove_account"_q,
					{ accountId },
					[=](QJsonObject reply) {
						if (guard.expired()) {
							return;
						}
						if (!HasError(reply)) {
							refreshCachedProfiles();
						}
						finish(HasError(reply) ? ErrorText(reply) : QString());
					});
			};
			if (!wasCurrent) {
				remove();
				return;
			}
			switchProfile(next, [=](QString error) {
				if (guard.expired()) {
					return;
				}
				if (!error.isEmpty()) {
					finish(error);
					return;
				}
				remove();
			});
		});
	}

	void moveProfileToTop(int accountId, Fn<void(QString)> done) {
		const auto guard = _alive;
		listProfiles([=](QJsonArray accounts) {
			if (guard.expired()) {
				return;
			}
			auto order = std::vector<int>();
			order.push_back(accountId);
			for (const auto &value : accounts) {
				const auto id = value.toObject().value(u"id"_q).toInt();
				if (id != accountId) {
					order.push_back(id);
				}
			}
			setProfilesOrder(order, std::move(done));
		});
	}

	void setProfilesOrder(const std::vector<int> &ids, Fn<void(QString)> done) {
		const auto guard = _alive;
		auto order = QJsonArray();
		for (const auto id : ids) {
			order.append(id);
		}
		call(
			u"set_accounts_order"_q,
			QJsonArray{ QJsonValue(order) },
			[=](QJsonObject reply) {
				if (!guard.expired()) {
					if (!HasError(reply)) {
						refreshCachedProfiles();
					}
					if (done) {
						done(HasError(reply) ? ErrorText(reply) : QString());
					}
				}
			});
	}

	void markProfileAllRead(int accountId, Fn<void(QString)> done) {
		const auto guard = _alive;
		call(
			u"marknoticed_all_chats"_q,
			{ accountId },
			[=](QJsonObject reply) {
				if (guard.expired()) {
					return;
				}
				if (!HasError(reply)) {
					if (_profileActivity) {
						_profileActivity->refreshProfiles();
					}
					if (accountId == _accountId) {
						loadDialogs();
					}
				}
				if (done) {
					done(HasError(reply) ? ErrorText(reply) : QString());
				}
			});
	}

	void loadProfileConfig(
			int accountId,
			const QString &key,
			Fn<void(QString, QString)> done) {
		const auto guard = _alive;
		call(
			u"get_config"_q,
			{ accountId, key },
			[=](QJsonObject reply) {
				if (guard.expired() || !done) {
					return;
				}
				if (HasError(reply)) {
					done({}, ErrorText(reply));
					return;
				}
				done(reply.value(u"result"_q).toString(), {});
			});
	}

	void saveProfileConfig(
			int accountId,
			const QString &key,
			const QString &value,
			Fn<void(QString)> done) {
		const auto guard = _alive;
		call(
			u"set_config"_q,
			{ accountId, key, value },
			[=](QJsonObject reply) {
				if (guard.expired() || !done) {
					return;
				}
				done(HasError(reply) ? ErrorText(reply) : QString());
			});
	}

	[[nodiscard]] QJsonArray cachedProfiles() const {
		auto result = QJsonArray();
		for (const auto &value : _cachedProfiles) {
			auto account = value.toObject();
			account.insert(u"selected"_q, account.value(u"id"_q).toInt() == _accountId);
			result.append(account);
		}
		return result;
	}

	void refreshCachedProfiles() {
		listProfiles(nullptr);
	}

	void listProfiles(Fn<void(QJsonArray)> done) {
		const auto guard = _alive;
		call(u"get_all_accounts"_q, {}, [=](QJsonObject reply) {
			if (guard.expired()) {
				return;
			}
			auto accounts = QJsonArray();
			if (!HasError(reply)) {
				for (const auto &value : reply.value(u"result"_q).toArray()) {
					auto account = value.toObject();
					account.insert(u"selected"_q, account.value(u"id"_q).toInt() == _accountId);
					accounts.append(account);
				}
				_cachedProfiles = accounts;
			}
			if (done) {
				done(accounts);
			}
		});
	}

	void resetAccountView() {
		_session->api().setInitialDialogs(ApiWrap::InitialDialogs::Waiting);
		Core::App().notifications().resetSession(_session);
		Core::App().closeMediaView();
		Media::Player::instance()->resetForAccountChange();
		// Detach the old account's chat and cancel its loading requests first.
		for (const auto &window : _session->windows()) {
			window->hideLayer(anim::type::normal);
			window->closeFolder();
			window->clearSectionStack(Window::SectionShow(
				Window::SectionShow::Way::ClearStack, anim::type::instant));
		}
		++_dialogsEpoch;
		_accountScope.invalidate();
		_permissionFocus = 0;
		_permissions->reset();
		_session->api().resetMediaForAccountChange();
		_session->recentPeers().resetForAccountChange();
		_session->topPeers().resetForAccountChange();
		_session->topBotApps().resetForAccountChange();
		_session->topGuestChatBots().resetForAccountChange();
		AccountViewRevision = AccountViewRevision.current() + 1;
		ComposerRevision = ComposerRevision.current() + 1;
		CloseWebxdcForAccount(_accountId);
		_session->data().histories().resetBackendRequests();
		++_selfAvatarRevision;
		_deletedMessages.clear();
		_messageChanges.clear();
		_pendingMuteChats.clear();
		_pendingContactBlocks.clear();
		_pendingContactRequests.clear();
		_knownListedChats.clear();
		_chatListSummaries.clear();
		++_dialogsRevision;
		_names.clear();
		_avatars.clear();
		_selfChat = 0;
		_selfAvatar.clear();
		GlobalSelfAvatarColor = QColor();
		GlobalSystemUsers.clear();
		_reload.stop();
		_partialReload.stop();
		_chatlistDiffTimer.stop();
		_draftDebounce.stop();
		_pendingDraft.reset();
		_dirtyChats.clear();
		_dialogsLoaded = false;
		_fullLoadInFlight = false;
		_metadataFetched.clear();
		_chatContacts.clear();
		_chatKinds.clear();
		_archivedChats.clear();
		PeerSubtitles.clear();
		GroupMemberCounts.clear();
		ChannelInfos.clear();
		ChannelViews.clear();
		SharedContacts.clear();
		GroupChats.clear();
		DirectChats.clear();
		CoreChatTypes.clear();
		SenderContacts.clear();
		CoreMessages.clear();
		CoreReadReceipts.clear();
		CoreSummaryStatuses.clear();
		WebxdcInfos.clear();
		WebxdcIcons.clear();
		WebxdcFetching.clear();
		WebxdcIconFetching.clear();
		WebxdcIconWaiters.clear();
		PhotoFiles.clear();
		PhotoImages.clear();
		DocumentFiles.clear();
		AvatarFiles.clear();
		AvatarPng.clear();
		PendingUploads.clear();
		ChannelRevision = ChannelRevision.current() + 1;
		_session->data().contactsNoChatsList()->clear();
		_session->data().contactsList()->clear();
		auto users = std::vector<not_null<UserData*>>();
		_session->data().enumerateUsers([&](not_null<UserData*> user) {
			users.push_back(user);
		});
		for (const auto &user : users) {
			user->setIsContact(false);
			user->setAbout(QString());
			if (user->id != peerFromUser(UserId(kSelfUserId))) {
				user->setName(QString(), QString(), QString(), QString());
			}
			if (const auto history = _session->data().historyLoaded(user)) {
				const auto pending = history->clientSideMessages();
				for (const auto item : pending) item->destroy();
				history->clearDrafts();
				history->clearFolder();
			}
			_session->data().deleteConversationLocally(user);
		}
		// DeleteChat marks an empty history as fully loaded. Profile changes
		// must leave these reused peers unloaded so opening them fetches Core.
		_session->data().histories().unloadAll();
		// Draft and history cleanup can reinsert dialogs. Detach every remaining
		// row through the session before clearing the list's counters: clear()
		// alone destroys rows but leaves Entry::chatListLinks pointing at them.
		auto entries = std::vector<not_null<Dialogs::Entry*>>();
		for (const auto &row : _session->data().chatsList()->indexed()->all()) {
			entries.push_back(row->entry());
		}
		for (const auto &entry : entries) {
			_session->data().removeChatListEntry(entry);
		}
		if (const auto archive = _session->data().folderLoaded(Data::Folder::kId)) {
			auto archivedEntries = std::vector<not_null<Dialogs::Entry*>>();
			for (const auto &row : archive->chatsList()->indexed()->all()) {
				archivedEntries.push_back(row->entry());
			}
			for (const auto &entry : archivedEntries) {
				_session->data().removeChatListEntry(entry);
			}
			archive->chatsList()->clear();
			archive->chatsList()->setLoaded(true);
		}
		_session->data().chatsList()->clear();
		_session->data().chatsList()->setLoaded(true);
		_session->data().contactsNoChatsList()->clear();
		_session->data().contactsList()->clear();
	}

	[[nodiscard]] MTPUser selfUser() const {
		return MakeUser(kSelfUserId, _selfName, true, _selfAvatar);
	}

	void switchProfile(int accountId, Fn<void(QString)> done) {
		if (_replies->hasUnsaved(_accountId)) {
			done(u"A notification reply has not finished saving. Open Saved replies before switching profiles."_q);
			return;
		}
		if (hasUnsavedPreparation()) {
			done(u"An attachment has not finished saving. Wait for it to finish, or remove the failed attachment before switching profiles."_q);
			return;
		}
		if (_switching) {
			done(u"A profile switch is already in progress."_q);
			return;
		}
		flushPendingDraft();
		_switching = true;
		const auto guard = _alive;
		call(u"select_account"_q, { accountId }, [=](QJsonObject selected) {
			if (guard.expired()) {
				return;
			}
			if (HasError(selected)) {
				_switching = false;
				done(ErrorText(selected));
				return;
			}
			resetAccountView();
			_accountId = accountId;
			SyncProfileTheme(CoreProfileThemeKey(_accountId));
			ProfileActivityRevision = ProfileActivityRevision.current() + 1;
			GlobalSelfAddress.clear();
			_connectivity = 0;
			refreshConnectivity();
			loadDialogs();
			const auto epoch = _dialogsEpoch;
			struct Self {
				QString name;
				QString avatar;
				QColor color;
				QString error;
				int left = 5;
			};
			const auto self = std::make_shared<Self>();
			const auto finish = [=] {
				if (guard.expired() || accountId != _accountId
					|| epoch != _dialogsEpoch || --self->left) {
					return;
				}
				_selfName = self->name.isEmpty() ? u"Me"_q : self->name;
				_selfAvatar = self->avatar;
				GlobalSelfAvatarColor = self->color;
				showSelfAvatar();
				loadSelfBio();
				refreshCachedProfiles();
				_switching = false;
				noticeSavedReplies();
				done(self->error);
			};
			ensureSelfChat([=](int) {
				finish();
			});
			call(u"list_transports"_q, { accountId }, [=](QJsonObject reply) {
				if (!HasError(reply)) {
					const auto transports = reply.value(u"result"_q).toArray();
					GlobalSelfAddress = transports.isEmpty()
						? QString()
						: transports.first().toObject().value(u"addr"_q).toString();
				}
				finish();
			});
			call(
				u"get_account_info"_q,
				{ accountId },
				[=](QJsonObject reply) {
					if (HasError(reply)) self->error = ErrorText(reply);
					else {
						self->color = QColor(reply.value(u"result"_q)
							.toObject().value(u"color"_q).toString());
					}
					finish();
				});
			call(
				u"get_config"_q,
				{ accountId, u"displayname"_q },
				[=](QJsonObject reply) {
					if (HasError(reply)) self->error = ErrorText(reply);
					else {
						self->name = reply.value(u"result"_q).toString();
					}
					finish();
				});
			call(
				u"get_config"_q,
				{ accountId, u"selfavatar"_q },
				[=](QJsonObject reply) {
					if (HasError(reply)) self->error = ErrorText(reply);
					else {
						self->avatar = reply.value(u"result"_q).toString();
					}
					finish();
				});
		});
	}

	void addProfile(const QString &name, Fn<void(QString)> done) {
		const auto guard = _alive;
		call(u"add_account"_q, {}, [=](QJsonObject created) {
			if (guard.expired()) {
				return;
			}
			if (HasError(created)) {
				done(ErrorText(created));
				return;
			}
			const auto id = created.value(u"result"_q).toInt();
			call(
				u"set_config"_q,
				{ id, u"displayname"_q, name },
				[=](QJsonObject named) {
					if (guard.expired()) {
						return;
					}
					if (HasError(named)) {
						done(ErrorText(named));
						return;
					}
					call(
						u"init_transports"_q,
						{ id, QJsonValue() },
						[=](QJsonObject ready) {
							if (guard.expired()) {
								return;
							}
							if (HasError(ready)) {
								done(ErrorText(ready));
								return;
							}
							switchProfile(id, std::move(done));
						});
				});
		});
	}

	void createNamedChat(
			bool channel,
			const QString &name,
			Fn<void(int, QString)> done) {
		const auto guard = _alive;
		const auto params = channel
			? QJsonArray{ _accountId, name }
			: QJsonArray{ _accountId, name, false };
		call(
			channel ? u"create_broadcast"_q : u"create_group_chat"_q,
			params,
			[=](QJsonObject reply) {
				if (guard.expired()) {
					return;
				}
				if (HasError(reply)) {
					done(0, ErrorText(reply));
					return;
				}
				const auto chatId = reply.value(u"result"_q).toInt();
				if (channel) {
					ChannelInfos.insert(chatId, QJsonObject{
						{ u"chatType"_q, u"OutBroadcast"_q },
						{ u"name"_q, name },
						{ u"contactIds"_q, QJsonArray() },
					});
					CoreChatTypes.insert(uint64(chatId), CoreChatType::OutBroadcast);
					ChannelRevision = ChannelRevision.current() + 1;
				} else {
					GroupChats.insert(uint64(chatId));
					CoreChatTypes.insert(uint64(chatId), CoreChatType::Group);
				}
				_names.insert(chatId, name);
				_session->data().processUsers(MTP_vector<MTPUser>(
					QVector<MTPUser>{ MakeUser(chatId, name, false) }));
				loadDialogs();
				done(chatId, QString());
			});
	}

	void setConfig(
			const QString &key,
			const QString &value,
			Fn<void(QString)> done) {
		const auto guard = _alive;
		const auto accountId = _accountId;
		call(
			u"set_config"_q,
			{ _accountId, key, value },
			[=](QJsonObject reply) {
				if (guard.expired()) {
					return;
				}
				if (!HasError(reply) && accountId == _accountId) {
					if (key == u"displayname"_q) {
						_selfName = value;
						_session->data().processUsers(MTP_vector<MTPUser>(
							QVector<MTPUser>{ selfUser() }));
						refreshCachedProfiles();
					} else if (key == u"selfstatus"_q) {
						_session->user()->setAbout(value.trimmed());
					}
				}
				done(HasError(reply) ? ErrorText(reply) : QString());
			});
	}

	void joinInviteQr(const QString &qr, Fn<void(QString)> done) {
		const auto guard = _alive;
		call(
			u"check_qr"_q,
			{ _accountId, qr },
			[=](QJsonObject checked) {
				if (guard.expired()) {
					return;
				}
				if (HasError(checked)) {
					done(ErrorText(checked));
					return;
				}
				call(
					u"secure_join"_q,
					{ _accountId, qr },
					[=](QJsonObject joined) {
						if (guard.expired()) {
							return;
						}
						done(HasError(joined) ? ErrorText(joined) : QString());
					});
			});
	}

	void addContact(
			const QString &name,
			const QString &email,
			Fn<void(int, QString)> done) {
		const auto guard = _alive;
		call(
			u"create_contact"_q,
			{ _accountId, email, name.isEmpty() ? QJsonValue::Null : QJsonValue(name) },
			[=](QJsonObject contact) {
				if (guard.expired()) {
					return;
				}
				if (HasError(contact)) {
					done(0, ErrorText(contact));
					return;
				}
				const auto contactId = contact.value(u"result"_q).toInt();
				call(
					u"create_chat_by_contact_id"_q,
					{ _accountId, contactId },
					[=](QJsonObject chat) {
						if (guard.expired()) {
							return;
						}
						if (HasError(chat)) {
							done(0, ErrorText(chat));
							return;
						}
						const auto chatId = chat.value(u"result"_q).toInt();
						const auto shown = name.isEmpty() ? email : name;
						_names.insert(chatId, shown);
						_session->data().processUsers(MTP_vector<MTPUser>(
							QVector<MTPUser>{ MakeUser(chatId, shown, false) }));
						loadDialogs();
						done(chatId, QString());
					});
			});
	}

	void listBlockedContacts(Fn<void(std::vector<BlockedContact>, QString)> done) {
		ReadCoreBlockedContacts([rpc = _rpc](QString method, QJsonArray params, DeltaRpc::Callback callback) {
			rpc->call(method, params, std::move(callback));
		}, _accountScope, _accountId, [=](std::vector<BlockedContact> contacts, QString error) {
			done(std::move(contacts), error);
		});
	}

	void setContactBlocked(int contact, bool blocked, Fn<void(QString)> done) {
		if (_pendingContactBlocks.contains(contact)) {
			done(u"Wait for the current blocking change to finish."_q);
			return;
		}
		_pendingContactBlocks.insert(contact);
		ChangeCoreContactBlocked([rpc = _rpc](QString method, QJsonArray params, DeltaRpc::Callback callback) {
			rpc->call(method, params, std::move(callback));
		}, _accountScope, _accountId, contact, blocked, [=](int chat, QString error) {
			_pendingContactBlocks.remove(contact);
			if (error.isEmpty() && blocked && chat > 0) {
				const auto peer = peerFromUser(UserId(peerUserForChat(chat)));
				for (const auto &window : _session->windows()) {
					if (window->activeChatCurrent().peer() == _session->data().peer(peer)) {
						window->clearSectionStack(Window::SectionShow(
							Window::SectionShow::Way::ClearStack, anim::type::instant));
					}
				}
			}
			loadDialogs();
			done(error);
		});
	}

	void listContacts(Fn<void(std::vector<ContactRow>, QString)> done, bool addressOnly) {
		const auto guard = _alive;
		const auto epoch = _dialogsEpoch;
		call(
			u"get_contacts"_q,
			{ _accountId, addressOnly ? 0x04 : 0x02, QJsonValue() },
			[=](QJsonObject reply) {
				if (guard.expired()) {
					return;
				}
				if (epoch != _dialogsEpoch) {
					done({}, u"Account changed."_q);
					return;
				}
				if (HasError(reply)) {
					done({}, ErrorText(reply));
					return;
				}
				auto rows = std::vector<ContactRow>();
				for (const auto &value : reply.value(u"result"_q).toArray()) {
					const auto contact = value.toObject();
					auto row = ContactRow();
					row.id = contact.value(u"id"_q).toInt();
					row.address = contact.value(u"address"_q).toString();
					row.avatar = contact.value(u"profileImage"_q).toString();
					row.lastSeen = contact.value(u"lastSeen"_q).toVariant().toLongLong();
					row.name = contact.value(u"displayName"_q).toString();
					if (row.name.isEmpty()) {
						row.name = contact.value(u"name"_q).toString();
					}
					if (row.name.isEmpty()) {
						row.name = contact.value(u"address"_q).toString();
					}
					if (row.id > 0 && !row.name.isEmpty()) {
						rows.push_back(std::move(row));
					}
				}
				done(std::move(rows), QString());
			});
	}

	void openContact(const ContactRow &contact, Fn<void(int, QString)> done) {
		const auto name = contact.name;
		OpenCoreContactChat(
			[rpc = _rpc](QString method, QJsonArray params, DeltaRpc::Callback callback) {
				rpc->call(method, params, std::move(callback));
			},
			_accountScope,
			_accountId,
			contact.id,
			[=](int chatId, QString error) {
				if (error.isEmpty() && chatId > 9) {
					_names.insert(chatId, name);
					_session->data().processUsers(MTP_vector<MTPUser>(
						QVector<MTPUser>{ MakeUser(chatId, name, false) }));
					loadDialogs();
				}
				done(chatId, error);
			});
	}

	void shareContact(int contactId, int userId, Fn<void(QString)> done) {
		const auto guard = _alive;
		const auto epoch = _dialogsEpoch;
		call(u"make_vcard"_q, { _accountId, QJsonArray{ contactId } },
			[=](QJsonObject reply) {
				if (guard.expired()) return;
				if (epoch != _dialogsEpoch || HasError(reply)) {
					done(HasError(reply) ? ErrorText(reply) : u"Account changed."_q);
					return;
				}
				const auto file = std::make_shared<QTemporaryFile>(QDir::tempPath() + u"/delta-contact-XXXXXX.vcf"_q);
				const auto card = reply.value(u"result"_q).toString().toUtf8();
				if (card.isEmpty() || !file->open() || file->write(card) != card.size() || !file->flush()) {
					done(u"Could not prepare the contact card."_q);
					return;
				}
				sendFile(userId, file->fileName(), QString(), u"Vcard"_q, 0,
					[=](int id, QString error) {
						if (guard.expired()) return;
						if (epoch != _dialogsEpoch) { done(u"Account changed."_q); return; }
						if (error.isEmpty() && id > 0) {
							addIncoming(chatForPeerUser(userId), id);
							loadDialogs();
						}
						// Keep the file alive until Core has copied it into its blob store.
						(void)file;
						done(error);
					});
			});
	}

	void accountRequest(const QString &method, const QJsonArray &args,
			Fn<void(QJsonValue, QString)> done) {
		auto params = QJsonArray{ _accountId };
		for (const auto &arg : args) params.append(arg);
		const auto guard = _alive;
		const auto epoch = _dialogsEpoch;
		call(method, params, [=](QJsonObject reply) {
			if (guard.expired()) return;
			if (epoch != _dialogsEpoch || HasError(reply)) {
				done({}, HasError(reply) ? ErrorText(reply) : u"Account changed."_q);
				return;
			}
			done(reply.value(u"result"_q), QString());
		});
	}

	void joinInviteChat(const QString &qr, Fn<void(int, QString)> done) {
		const auto guard = _alive;
		accountRequest(u"secure_join"_q, { qr }, [=](QJsonValue result, QString error) {
			if (guard.expired()) return;
			const auto chatId = result.toInt();
			if (!error.isEmpty() || chatId <= 0) {
				done(0, error.isEmpty() ? u"Could not join this invitation."_q : error);
				return;
			}
			channelRequest(chatId, u"get_full_chat_by_id"_q, {}, [=](QJsonValue value, QString failure) {
				if (guard.expired()) return;
				if (!failure.isEmpty()) { done(0, failure); return; }
				const auto name = value.toObject().value(u"name"_q).toString();
				_names.insert(chatId, name);
				_session->data().user(UserId(chatId))->setName(name, QString(), QString(), QString());
				loadDialogs();
				done(chatId, QString());
			});
		});
	}

	void setChatMute(int userId, int seconds) {
		const auto chat = chatForPeerUser(userId);
		if (_pendingMuteChats.contains(chat)) {
			reportError(u"Wait for the current notification change to finish."_q);
			return;
		}
		_pendingMuteChats.insert(chat);
		SetCoreChatMute([rpc = _rpc](QString method, QJsonArray params, DeltaRpc::Callback done) {
			rpc->call(method, params, std::move(done));
		}, _accountScope, _accountId, chat, seconds, [=](QString error) {
			_pendingMuteChats.remove(chat);
			if (!error.isEmpty()) reportError(error);
			_reload.start();
		});
	}

	void channelRequest(int userId, const QString &method, const QJsonArray &args,
			Fn<void(QJsonValue, QString)> done) {
		auto params = QJsonArray{ _accountId, chatForPeerUser(userId) };
		for (const auto &arg : args) params.append(arg);
		const auto guard = _alive;
		const auto epoch = _dialogsEpoch;
		call(method, params, [=](QJsonObject reply) {
			if (guard.expired()) return;
			if (epoch != _dialogsEpoch || HasError(reply)) {
				done({}, HasError(reply) ? ErrorText(reply) : u"Account changed."_q);
				return;
			}
			const auto result = reply.value(u"result"_q);
			if (method == u"get_full_chat_by_id"_q) {
				const auto object = result.toObject();
				const auto chat = chatForPeerUser(userId);
				if (RememberCoreChat(uint64(chat), object)) {
					ChannelInfos.insert(userId, object);
					ChannelRevision = ChannelRevision.current() + 1;
					_session->changes().peerUpdated(_session->data().user(UserId(userId)), Data::PeerUpdate::Flag::OnlineStatus);
				}
				_permissions->refreshObserved(
					_accountScope,
					_accountId,
					chat,
					_permissionFocus);
			} else if (!method.startsWith(u"get_"_q)) {
				_reload.start();
			}
			done(result, QString());
		});
	}

	void sendChannelInvite(int channelUserId, int recipientUserId, Fn<void(QString)> done) {
		const auto guard = _alive;
		const auto epoch = _dialogsEpoch;
		channelRequest(channelUserId, u"get_chat_securejoin_qr_code"_q, {}, [=](QJsonValue value, QString error) {
			if (guard.expired()) return;
			if (!error.isEmpty()) { done(error); return; }
			const auto text = u"Join %1\n%2"_q.arg(_names.value(chatForPeerUser(channelUserId)), value.toString());
			sendText(recipientUserId, text, 0, [=](int id, QString failure) {
				if (guard.expired()) return;
				if (epoch != _dialogsEpoch) { done(u"Account changed."_q); return; }
				if (failure.isEmpty() && id > 0) {
					addIncoming(chatForPeerUser(recipientUserId), id);
					_reload.start();
				}
				done(failure);
			});
		});
	}

	void loadChannelInvite(int userId, Fn<void(QString, QString, QString)> done) {
		const auto guard = _alive;
		const auto epoch = _dialogsEpoch;
		channelRequest(userId, u"get_chat_securejoin_qr_code"_q, {}, [=](QJsonValue value, QString error) {
			if (guard.expired()) return;
			if (!error.isEmpty()) { done({}, {}, error); return; }
			const auto text = value.toString();
			call(u"create_qr_svg"_q, { text }, [=](QJsonObject reply) {
				if (guard.expired()) return;
				if (epoch != _dialogsEpoch || HasError(reply)) {
					done({}, {}, HasError(reply) ? ErrorText(reply) : u"Account changed."_q);
					return;
				}
				done(text, reply.value(u"result"_q).toString(), QString());
			});
		});
	}

	void createGroup(
			const QString &name,
			const QString &description,
			const std::vector<int> &contactIds,
			const QString &imagePath,
			Fn<void(int, QString)> done,
			bool channel = false) {
		const auto guard = _alive;
		const auto epoch = _dialogsEpoch;
		call(
			channel ? u"create_broadcast"_q : u"create_group_chat"_q,
			channel ? QJsonArray{ _accountId, name } : QJsonArray{ _accountId, name, false },
			[=](QJsonObject reply) {
				if (guard.expired()) {
					return;
				}
				if (HasError(reply)) {
					done(0, ErrorText(reply));
					return;
				}
				if (epoch != _dialogsEpoch) { done(0, u"Account changed."_q); return; }
				const auto chatId = reply.value(u"result"_q).toInt();
				if (channel) {
					ChannelInfos.insert(chatId, QJsonObject{
						{ u"chatType"_q, u"OutBroadcast"_q },
						{ u"name"_q, name },
						{ u"contactIds"_q, QJsonArray() },
					});
					CoreChatTypes.insert(uint64(chatId), CoreChatType::OutBroadcast);
					ChannelRevision = ChannelRevision.current() + 1;
				} else {
					GroupChats.insert(uint64(chatId));
					CoreChatTypes.insert(uint64(chatId), CoreChatType::Group);
				}
				struct Step {
					std::vector<QString> methods;
					std::vector<QJsonArray> params;
					int index = 0;
				};
				const auto steps = std::make_shared<Step>();
				if (!description.isEmpty()) {
					steps->methods.push_back(u"set_chat_description"_q);
					steps->params.push_back({
						_accountId,
						chatId,
						description,
					});
				}
				if (!imagePath.isEmpty()) {
					steps->methods.push_back(u"set_chat_profile_image"_q);
					steps->params.push_back({
						_accountId,
						chatId,
						imagePath,
					});
				}
				for (const auto contactId : contactIds) {
					if (contactId <= 1) {
						continue;
					}
					steps->methods.push_back(u"add_contact_to_chat"_q);
					steps->params.push_back({
						_accountId,
						chatId,
						contactId,
					});
				}
				const auto next = std::make_shared<Fn<void()>>();
				const auto weakNext = std::weak_ptr<Fn<void()>>(next);
				*next = [=] {
					if (guard.expired() || epoch != _dialogsEpoch) {
						return;
					}
					if (steps->index >= int(steps->methods.size())) {
						_names.insert(chatId, name);
						_session->data().processUsers(MTP_vector<MTPUser>(
							QVector<MTPUser>{ MakeUser(chatId, name, false) }));
						loadDialogs();
						done(chatId, QString());
						return;
					}
					const auto index = steps->index++;
					const auto continuation = weakNext.lock();
					call(
						steps->methods[index],
						steps->params[index],
						[=](QJsonObject one) {
							if (guard.expired() || epoch != _dialogsEpoch) {
								return;
							}
							if (HasError(one)) {
								if (channel) {
									loadDialogs();
								} else {
									GroupChats.remove(uint64(chatId));
									CoreChatTypes.remove(uint64(chatId));
									call(u"delete_chat"_q, { _accountId, chatId }, [](QJsonObject) {});
								}
								done(channel ? chatId : 0, ErrorText(one));
								return;
							}
							if (continuation) (*continuation)();
						});
				};
				(*next)();
			});
	}

private:
	[[nodiscard]] int peerUserForChat(int chatId) const {
		return (chatId == _selfChat) ? kSelfUserId : chatId;
	}
	[[nodiscard]] int chatForPeerUser(int userId) const {
		return (userId == kSelfUserId) ? _selfChat : userId;
	}

	void reply(
			not_null<MTP::Instance*> instance,
			mtpRequestId requestId,
			Fn<void(mtpBuffer&)> write) {
		const auto weak = base::make_weak(_session);
		const auto guard = _alive;
		const auto epoch = _dialogsEpoch;
		crl::on_main([=] {
			const auto session = weak.get();
			if (guard.expired() || !session || &session->mtp() != instance.get()) {
				return;
			}
			if (!instance->hasCallback(requestId)) {
				return;
			}
			if (epoch != _dialogsEpoch) {
				return fail(instance, requestId, u"DELTA_ACCOUNT_CHANGED"_q);
			}
			auto response = MTP::Response();
			response.requestId = requestId;
			write(response.reply);
			instance->processCallback(response);
		});
	}

	void fail(
			not_null<MTP::Instance*> instance,
			mtpRequestId requestId,
			const QString &type) {
		reply(instance, requestId, [=](mtpBuffer &to) {
			MTPRpcError(MTP_rpc_error(
				MTP_int(400),
				MTP_string(type)
			)).write(to);
		});
	}

	void answerFile(
			not_null<MTP::Instance*> instance,
			mtpRequestId requestId,
			WordReader &reader) {
		reader.u32(); // flags
		const auto location = reader.u32();
		auto photoId = qint64(0);
		auto path = QString();
		if (location == mtpc_inputPhotoFileLocation
			|| location == mtpc_inputDocumentFileLocation) {
			photoId = reader.i64();
			reader.i64(); // access_hash
			reader.string(); // file_reference
			reader.string(); // thumb_size
			path = PhotoFiles.value(photoId);
			if (path.isEmpty()) {
				path = DocumentFiles.value(photoId);
			}
		} else if (location == mtpc_inputPeerPhotoFileLocation) {
			reader.u32(); // location flags
			ReadInputPeerUser(reader);
			photoId = reader.i64();
			path = AvatarFiles.value(photoId);
		} else {
			return fail(instance, requestId, u"DELTA_FILE_UNSUPPORTED"_q);
		}
		const auto offset = reader.i64();
		const auto limit = reader.i32();
		if (!reader.ok() || path.isEmpty()) {
			return fail(instance, requestId, u"DELTA_FILE_MISSING"_q);
		}
		const auto peerPhoto = (location == mtpc_inputPeerPhotoFileLocation);
		auto bytes = QByteArray();
		auto png = false;
		if (peerPhoto) {
			auto encoded = AvatarPng.value(photoId);
			if (encoded.isEmpty()) {
				const auto image = ::Images::Read({
					.path = path,
					.maxSize = QSize(256, 256),
				}).image;
				if (!image.isNull()) {
					auto buffer = QBuffer(&encoded);
					buffer.open(QIODevice::WriteOnly);
					image.save(&buffer, "PNG");
					if (!encoded.isEmpty()) {
						AvatarPng.insert(photoId, encoded);
					}
				}
			}
			if (!encoded.isEmpty()) {
				png = true;
				if (offset < encoded.size()) {
					const auto chunk = (limit > 0) ? int(limit) : encoded.size();
					bytes = encoded.mid(int(offset), chunk);
				}
			}
		}
		if (!png) {
			auto file = QFile(path);
			if (!file.open(QIODevice::ReadOnly) || !file.seek(offset)) {
				return fail(instance, requestId, u"DELTA_FILE_MISSING"_q);
			}
			const auto chunk = (limit > 0) ? qint64(limit) : qint64(1 << 20);
			bytes = file.read(chunk);
		}
		const auto lower = path.toLower();
		const auto audio = lower.endsWith(u".ogg"_q)
			|| lower.endsWith(u".oga"_q)
			|| lower.endsWith(u".opus"_q)
			|| lower.endsWith(u".m4a"_q)
			|| lower.endsWith(u".mp3"_q);
		const auto type = png
			? MTPstorage_FileType(MTP_storage_filePng())
			: lower.endsWith(u".png"_q)
			? MTPstorage_FileType(MTP_storage_filePng())
			: lower.endsWith(u".gif"_q)
			? MTPstorage_FileType(MTP_storage_fileGif())
			: lower.endsWith(u".webp"_q)
			? MTPstorage_FileType(MTP_storage_fileWebp())
			: audio
			? MTPstorage_FileType(MTP_storage_fileMp3())
			: MTPstorage_FileType(MTP_storage_fileJpeg());
		const auto boxed = MTPupload_File(MTP_upload_file(
			type,
			MTP_int(int(QFileInfo(path).lastModified().toSecsSinceEpoch())),
			MTP_bytes(bytes)));
		this->reply(instance, requestId, [=](mtpBuffer &to) {
			boxed.write(to);
		});
	}

	void loadSearchHits(
			int fallbackUser,
			const std::vector<int> &ids,
			Fn<void(QVector<MTPMessage>, QVector<MTPUser>, QString)> done) {
		if (ids.empty()) {
			done({}, {}, {});
			return;
		}
		struct Hit {
			int chatId = 0;
			QJsonObject data;
		};
		struct State {
			std::vector<Hit> hits;
			int remaining = 0;
			QString error;
			bool finished = false;
		};
		const auto state = std::make_shared<State>();
		state->hits.resize(ids.size());
		state->remaining = int(ids.size());
		const auto guard = _alive;
		const auto epoch = _dialogsEpoch;
		const auto accountId = _accountId;
		const auto accountValid = _accountScope.guard();
		const auto stillHere = [=] {
			return !guard.expired()
				&& accountValid()
				&& epoch == _dialogsEpoch
				&& accountId == _accountId;
		};
		const auto finish = [=](
				QVector<MTPMessage> messages,
				QVector<MTPUser> users,
				QString error) {
			if (state->finished || !stillHere()) {
				return;
			}
			state->finished = true;
			done(std::move(messages), std::move(users), std::move(error));
		};
		const auto failPage = [=](const QString &error) {
			finish(
				{},
				{},
				error.isEmpty() ? kSearchChatMetadataUnavailable : error);
		};
		const auto applyUsers = [=] {
			if (!stillHere()) {
				return;
			}
			auto users = QVector<MTPUser>();
			users.push_back(selfUser());
			auto seenUsers = QSet<int>();
			auto messages = QVector<MTPMessage>();
			for (const auto &hit : state->hits) {
				auto peerUser = fallbackUser;
				if (!peerUser) {
					peerUser = peerUserForChat(hit.chatId);
				}
				if (!peerUser) {
					failPage(u"Core returned invalid search results."_q);
					return;
				}
				if (peerUser != kSelfUserId && !seenUsers.contains(peerUser)) {
					const auto chatId = chatForPeerUser(peerUser);
					const auto name = _names.value(chatId);
					if (!SearchChatNameUsable(name)) {
						failPage(kSearchChatMetadataUnavailable);
						return;
					}
					seenUsers.insert(peerUser);
					users.push_back(MakeUser(
						peerUser,
						name,
						false,
						_avatars.value(chatId)));
				}
				messages.push_back(MessageFromJson(peerUser, hit.data));
			}
			finish(std::move(messages), std::move(users), {});
		};
		const auto hydrate = [=] {
			if (!stillHere()) {
				return;
			}
			if (!state->error.isEmpty()) {
				failPage(state->error);
				return;
			}
			std::vector<int> missing;
			auto seen = QSet<int>();
			for (const auto &hit : state->hits) {
				if (seen.contains(hit.chatId)
					|| SearchChatNameUsable(_names.value(hit.chatId))) {
					continue;
				}
				seen.insert(hit.chatId);
				missing.push_back(hit.chatId);
			}
			if (missing.empty()) {
				applyUsers();
				return;
			}
			ReadSearchChatMetadata(
				[rpc = _rpc](
						QString method,
						QJsonArray params,
						DeltaRpc::Callback callback) {
					rpc->call(method, params, std::move(callback));
				},
				_accountScope,
				accountId,
				missing,
				[=](SearchChatMetadataResult result) {
					if (!stillHere()) {
						return;
					}
					for (auto i = result.chats.cbegin();
						i != result.chats.cend();
						++i) {
						const auto &payload = i.value();
						if (!SearchChatNameUsable(payload.name)) {
							continue;
						}
						_names.insert(payload.chatId, payload.name);
						_avatars.insert(payload.chatId, payload.avatar);
						RememberCoreChat(
							uint64(payload.chatId),
							payload.json);
					}
					for (const auto chat : missing) {
						if (!SearchChatNameUsable(_names.value(chat))) {
							failPage(result.error.isEmpty()
								? kSearchChatMetadataUnavailable
								: result.error);
							return;
						}
					}
					applyUsers();
				});
		};
		for (auto i = 0; i != int(ids.size()); ++i) {
			if (!stillHere()) {
				return;
			}
			const auto msgId = ids[i];
			fetchMessage(msgId, [=](QJsonObject one) {
				if (!stillHere()) {
					return;
				}
				if (state->error.isEmpty()) {
					if (HasError(one)) {
						state->error = ErrorText(one);
					} else if (const auto data = SearchHitMessage(one, msgId)) {
						state->hits[i] = Hit{
							data->value(u"chatId"_q).toInt(),
							*data,
						};
					} else {
						state->error = u"Core returned invalid search results."_q;
					}
				}
				if (--state->remaining == 0) {
					hydrate();
				}
			});
		}
	}

	void answerSearch(
			not_null<MTP::Instance*> instance,
			mtpRequestId requestId,
			WordReader &reader,
			bool global) {
		const auto flags = reader.u32();
		auto userId = 0;
		auto query = QString();
		if (global) {
			if (flags & 1) {
				reader.i32();
			}
			if (flags & 16) {
				const auto channel = reader.u32();
				if (channel != mtpc_inputChannelEmpty) {
					reader.i64();
					reader.i64();
				}
			}
			query = reader.string();
		} else {
			userId = ReadInputPeerUser(reader);
			query = reader.string();
		}
		if (!reader.ok()) {
			return fail(instance, requestId, u"DELTA_BAD_REQUEST"_q);
		}
		const auto guard = _alive;
		const auto epoch = _dialogsEpoch;
		searchMessages(userId, query, [=](
				QVector<MTPMessage> messages,
				QVector<MTPUser> users,
				QString error) {
			if (guard.expired() || epoch != _dialogsEpoch) {
				return;
			}
			if (!error.isEmpty()) {
				return fail(instance, requestId, u"DELTA_SEARCH_FAILED"_q);
			}
			const auto boxed = MTPmessages_Messages(MTP_messages_messages(
				MTP_vector<MTPMessage>(messages),
				MTP_vector<MTPForumTopic>(),
				MTP_vector<MTPChat>(),
				MTP_vector<MTPUser>(users)));
			this->reply(instance, requestId, [=](mtpBuffer &to) {
				boxed.write(to);
			});
		});
	}

	void answerContacts(
			not_null<MTP::Instance*> instance,
			mtpRequestId requestId,
			WordReader &reader) {
		reader.u32();
		const auto query = reader.string().trimmed();
		if (!reader.ok()) {
			return fail(instance, requestId, u"DELTA_BAD_REQUEST"_q);
		}
		const auto guard = _alive;
		const auto epoch = _dialogsEpoch;
		call(
			u"get_contacts"_q,
			{ _accountId, 0, query },
			[=](QJsonObject reply) {
				if (guard.expired()) {
					return;
				}
				if (epoch != _dialogsEpoch) {
					return fail(instance, requestId, u"DELTA_ACCOUNT_CHANGED"_q);
				}
				auto users = QVector<MTPUser>();
				auto peers = QVector<MTPPeer>();
				auto seen = QSet<uint64>();
				users.push_back(selfUser());
				if (query.isEmpty()
					|| _selfName.contains(query, Qt::CaseInsensitive)
					|| GlobalSelfAddress.contains(query, Qt::CaseInsensitive)) {
					peers.push_back(MTP_peerUser(MTP_long(kSelfUserId)));
					seen.insert(uint64(kSelfUserId));
				}
				for (auto i = _names.constBegin(); i != _names.constEnd(); ++i) {
					const auto userId = uint64(peerUserForChat(i.key()));
					if (userId == uint64(kSelfUserId) || seen.contains(userId)) {
						continue;
					}
					if (i.value().contains(query, Qt::CaseInsensitive)) {
						users.push_back(MakeUser(
							userId,
							i.value(),
							false,
							_avatars.value(i.key())));
						peers.push_back(MTP_peerUser(MTP_long(userId)));
						seen.insert(userId);
					}
				}
				if (!HasError(reply)) {
					for (const auto &v : reply.value(u"result"_q).toArray()) {
						const auto c = v.toObject();
						const auto cid = c.value(u"id"_q).toInt();
						if (cid <= 9) continue;
						const auto userId = kContactUserIdBase + uint64(cid);
						if (seen.contains(userId)) continue;
						auto name = c.value(u"displayName"_q).toString().trimmed();
						const auto addr = c.value(u"address"_q).toString().trimmed();
						if (name.isEmpty()) name = addr;
						if (name.isEmpty()) continue;
						if (!query.isEmpty()
							&& !name.contains(query, Qt::CaseInsensitive)
							&& !addr.contains(query, Qt::CaseInsensitive)) {
							continue;
						}
						ContactRow row;
						row.id = cid;
						row.name = name;
						row.address = addr;
						row.avatar = c.value(u"profileImage"_q).toString();
						row.lastSeen = c.value(u"lastSeen"_q).toVariant().toLongLong();
						SenderContacts.insert(userId, row);
						users.push_back(MakeUser(userId, name, false, row.avatar));
						peers.push_back(MTP_peerUser(MTP_long(userId)));
						seen.insert(userId);
					}
				}
				const auto boxed = MTPcontacts_Found(MTP_contacts_found(
					MTP_vector<MTPPeer>(peers),
					MTP_vector<MTPPeer>(),
					MTP_vector<MTPChat>(),
					MTP_vector<MTPUser>(users)));
				this->reply(instance, requestId, [=](mtpBuffer &to) {
					boxed.write(to);
				});
			});
	}

	void answerHistory(
			not_null<MTP::Instance*> instance,
			mtpRequestId requestId,
			WordReader &reader) {
		const auto userId = ReadInputPeerUser(reader);
		const auto offsetId = reader.i32();
		reader.i32(); // offset_date
		const auto addOffset = reader.i32();
		const auto limit = std::max(reader.i32(), 1);
		if (!reader.ok() || !userId) {
			return fail(instance, requestId, u"DELTA_BAD_REQUEST"_q);
		}
		const auto guard = _alive;
		const auto epoch = _dialogsEpoch;
		const auto runForChat = [=](int chatId) {
			if (guard.expired()) {
				return;
			}
			if (epoch != _dialogsEpoch) {
				return fail(instance, requestId, u"DELTA_ACCOUNT_CHANGED"_q);
			}
			if (chatId <= 0) {
				auto users = QVector<MTPUser>();
				users.push_back(selfUser());
				const auto boxed = MTPmessages_Messages(MTP_messages_messages(
					MTP_vector<MTPMessage>(),
					MTP_vector<MTPForumTopic>(),
					MTP_vector<MTPChat>(),
					MTP_vector<MTPUser>(users)));
				this->reply(instance, requestId, [=](mtpBuffer &to) {
					boxed.write(to);
				});
				return;
			}
			_permissions->ensure(_accountScope, _accountId, chatId);
			ensureChatMetadata(chatId);
			call(
				u"get_basic_chat_info"_q,
				{ _accountId, chatId },
				[=](QJsonObject info) {
					if (guard.expired() || epoch != _dialogsEpoch || HasError(info)) {
						return;
					}
					const auto json = info.value(u"result"_q).toObject();
					if (RememberCoreChat(uint64(chatId), json)) {
						if (const auto peer = _session->data().peerLoaded(
								peerFromUser(UserId(userId)))) {
							_session->changes().peerUpdated(
								peer,
								Data::PeerUpdate::Flag::Rights
									| Data::PeerUpdate::Flag::OnlineStatus
									| Data::PeerUpdate::Flag::FullInfo);
						}
					}
				});
			const auto historyStart = crl::now();
			call(
				u"get_message_ids"_q,
				{ _accountId, chatId, false, false },
				[=](QJsonObject reply) {
					if (guard.expired()) {
						return;
					}
					if (epoch != _dialogsEpoch) {
						return fail(instance, requestId, u"DELTA_ACCOUNT_CHANGED"_q);
					}
					if (HasError(reply)) {
						return fail(instance, requestId, u"DELTA_RPC"_q);
					}
					auto rawIds = std::vector<int>();
					for (const auto &value : reply.value(u"result"_q).toArray()) {
						const auto id = value.toInt();
						if (id > 0) {
							rawIds.push_back(id);
						}
					}
					auto page = HistoryPage(rawIds, offsetId, addOffset, limit);
					if (!page) {
						// Treat an absent offset_id as a boundary (strictly older
						// than offset_id in newest-first order) instead of failing.
						auto newestFirst = rawIds;
						std::reverse(newestFirst.begin(), newestFirst.end());
						auto base = 0;
						if (offsetId > 0) {
							base = int(newestFirst.size());
							for (auto i = 0; i != int(newestFirst.size()); ++i) {
								if (newestFirst[i] < offsetId) {
									base = i;
									break;
								}
							}
						}
						const auto end = std::clamp(
							base + addOffset + limit,
							0,
							int(newestFirst.size()));
						const auto start = std::clamp(base + addOffset, 0, end);
						page = std::vector<int>(
							newestFirst.begin() + start,
							newestFirst.begin() + end);
					}
					auto ids = page ? *page : std::vector<int>();
					const auto count = int(ids.size());
					auto users = QVector<MTPUser>();
					users.push_back(selfUser());
					if (userId != kSelfUserId) {
						users.push_back(MakeUser(
							userId,
							_names.value(chatId),
							false,
							_avatars.value(chatId)));
					}
					if (!count) {
						LOG(("Delta: answerHistory user=%1 chat=%2 off=%3 add=%4 lim=%5 raw=%6 sel=0 built=0")
							.arg(userId)
							.arg(chatId)
							.arg(offsetId)
							.arg(addOffset)
							.arg(limit)
							.arg(int(rawIds.size())));
						const auto boxed = MTPmessages_Messages(MTP_messages_messages(
							MTP_vector<MTPMessage>(),
							MTP_vector<MTPForumTopic>(),
							MTP_vector<MTPChat>(),
							MTP_vector<MTPUser>(users)));
						this->reply(instance, requestId, [=](mtpBuffer &to) {
							boxed.write(to);
						});
						return;
					}
					QJsonArray batchIds;
					for (auto i = 0; i != count; ++i) {
						batchIds.append(ids[i]);
					}
					const auto accountId = _accountId;
					const auto asked = _messageChanges.now();
					call(
						u"get_messages"_q,
						{ accountId, batchIds },
						[=](QJsonObject batchReply) {
							if (guard.expired()) {
								return;
							}
							if (epoch != _dialogsEpoch) {
								return fail(instance, requestId, u"DELTA_ACCOUNT_CHANGED"_q);
							}
							if (HasError(batchReply)) {
								reportError(ErrorText(batchReply));
								return fail(instance, requestId, u"DELTA_HISTORY_FAILED"_q);
							}
							const auto map = batchReply.value(u"result"_q).toObject();
							const auto isOutBroadcast =
								(ChannelInfos.value(chatId).value(u"chatType"_q).toString()
									== u"OutBroadcast"_q);
							auto messages = QVector<MTPMessage>();
							messages.reserve(count);
							auto receiptRpcs = 0;
							for (auto i = 0; i != count; ++i) {
								const auto msgId = ids[i];
								if (_deletedMessages.contains(msgId)) {
									continue;
								}
								const auto one = map.value(QString::number(msgId)).toObject();
								if (one.value(u"kind"_q).toString() != u"message"_q) {
									continue;
								}
								const auto built = buildMessageFromJson(userId, one);
								messages.push_back(built);
								if (_messageChanges.changedSince(msgId, asked)) {
									addIncoming(chatId, msgId);
								}
								const auto msgState = one.value(u"state"_q).toInt();
								if (!one.value(u"isInfo"_q).toBool()
									&& (isOutBroadcast
										|| (one.value(u"fromId"_q).toInt() == 1
											&& msgState == 26))) {
									++receiptRpcs;
									call(u"get_message_read_receipt_count"_q, { accountId, msgId }, [=](QJsonObject cnt) {
										if (guard.expired() || epoch != _dialogsEpoch || _deletedMessages.contains(msgId)) return;
										if (!HasError(cnt)) {
											const auto n = cnt.value(u"result"_q).toInt();
											CoreReadReceipts.insert(msgId, n);
											if (isOutBroadcast) {
												ChannelViews.insert(msgId, n);
											}
											if (const auto item = _session->data().message(
													peerFromUser(UserId(userId)), MsgId(msgId))) {
												_session->data().requestItemViewRefresh(item);
												if (item->history()->lastMessage() == item) {
													item->history()->updateChatListEntry();
												}
											}
										}
									});
								}
							}
							LOG(("Delta: answerHistory user=%1 chat=%2 off=%3 add=%4 lim=%5 raw=%6 sel=%7 built=%8 receipts=%9 ms=%10")
								.arg(userId)
								.arg(chatId)
								.arg(offsetId)
								.arg(addOffset)
								.arg(limit)
								.arg(int(rawIds.size()))
								.arg(count)
								.arg(int(messages.size()))
								.arg(receiptRpcs)
								.arg(crl::now() - historyStart));
							const auto boxed = MTPmessages_Messages(MTP_messages_messages(
								MTP_vector<MTPMessage>(messages),
								MTP_vector<MTPForumTopic>(),
								MTP_vector<MTPChat>(),
								MTP_vector<MTPUser>(users)));
							this->reply(instance, requestId, [=](mtpBuffer &to) {
								boxed.write(to);
							});
						});
				});
		};
		const auto chatId = chatForPeerUser(userId);
		if (chatId <= 0 && userId == kSelfUserId) {
			ensureSelfChat(runForChat);
		} else {
			runForChat(chatId);
		}
	}

	void answerSend(
			not_null<MTP::Instance*> instance,
			mtpRequestId requestId,
			WordReader &reader) {
		const auto flags = reader.u32();
		const auto userId = ReadInputPeerUser(reader);
		auto quotedId = 0;
		if (flags & 1) {
			const auto replyType = reader.u32();
			if (replyType == mtpc_inputReplyToMessage) {
				const auto replyFlags = reader.u32();
				quotedId = reader.i32();
				if (replyFlags & 1) {
					reader.i32();
				}
				if (replyFlags & 2) {
					ReadInputPeerUser(reader);
				}
				if (replyFlags & 4) {
					reader.string();
				}
				if (replyFlags & 8) {
					return fail(instance, requestId, u"DELTA_REPLY_UNSUPPORTED"_q);
				}
				if (replyFlags & 16) {
					reader.i32();
				}
			} else if (replyType == mtpc_inputReplyToEphemeralMessage) {
				quotedId = reader.i32();
			} else if (replyType == mtpc_inputReplyToStory) {
				ReadInputPeerUser(reader);
				reader.i32();
			} else if (replyType == mtpc_inputReplyToMonoForum) {
				ReadInputPeerUser(reader);
			}
		}
		const auto text = reader.string();
		if (!reader.ok() || !userId) {
			return fail(instance, requestId, u"DELTA_BAD_REQUEST"_q);
		}
		const auto guard = _alive;
		confirmOutgoing(userId, [=](int chatId, QString error) {
			if (guard.expired()) {
				return;
			}
			if (!error.isEmpty() || chatId <= 0) {
				reportError(error.isEmpty() ? kCoreSendUnknown : error);
				return fail(instance, requestId, u"DELTA_SEND_DENIED"_q);
			}
			QJsonObject data;
			data.insert(u"text"_q, text);
			if (quotedId > 0) {
				data.insert(u"quotedMessageId"_q, quotedId);
			}
			call(
				u"send_msg"_q,
				{ _accountId, chatId, data },
				[=](QJsonObject result) {
					if (guard.expired()) {
						return;
					}
					if (HasError(result)) {
						return fail(instance, requestId, u"DELTA_SEND_FAILED"_q);
					}
					const auto id = result.value(u"result"_q).toInt();
					const auto date = int(QDateTime::currentSecsSinceEpoch());
					const auto boxed = MTPUpdates(MTP_updateShortSentMessage(
						MTP_flags(MTPDupdateShortSentMessage::Flag::f_out),
						MTP_int(id),
						MTP_int(0),
						MTP_int(0),
						MTP_int(date),
						MTPMessageMedia(),
						MTPVector<MTPMessageEntity>(),
						MTPint()));
					this->reply(instance, requestId, [=](mtpBuffer &to) {
						boxed.write(to);
					});
				});
		});
	}

	void answerRead(
			not_null<MTP::Instance*> instance,
			mtpRequestId requestId,
			WordReader &reader) {
		const auto userId = ReadInputPeerUser(reader);
		const auto maxId = reader.i32();
		if (!reader.ok() || !userId) {
			return fail(instance, requestId, u"DELTA_BAD_REQUEST"_q);
		}
		const auto guard = _alive;
		const auto accountId = _accountId;
		const auto epoch = _dialogsEpoch;
		const auto runRead = [=](int chatId) {
			if (guard.expired()) {
				return;
			}
			if (epoch != _dialogsEpoch) {
				return fail(instance, requestId, u"DELTA_ACCOUNT_CHANGED"_q);
			}
			if (chatId <= 0) {
				const auto boxed = MTPmessages_AffectedMessages(
					MTP_messages_affectedMessages(MTP_int(0), MTP_int(0)));
				this->reply(instance, requestId, [=](mtpBuffer &to) { boxed.write(to); });
				return;
			}
			const auto historyStart = crl::now();
			call(
				u"get_message_ids"_q,
				{ accountId, chatId, false, false },
				[=](QJsonObject reply) {
					if (guard.expired()) {
						return;
					}
					if (epoch != _dialogsEpoch) {
						return fail(instance, requestId, u"DELTA_ACCOUNT_CHANGED"_q);
					}
					if (HasError(reply)) {
						reportError(ErrorText(reply));
						return fail(instance, requestId, u"DELTA_READ_FAILED"_q);
					}
					auto seen = QJsonArray();
					for (const auto &value : reply.value(u"result"_q).toArray()) {
						const auto id = value.toInt();
						if (id <= 0) continue;
						if (maxId <= 0 || id <= maxId) {
							seen.append(id);
						}
						if (maxId > 0 && id == maxId) {
							break;
						}
					}
					call(u"markseen_msgs"_q, { accountId, seen }, [=](QJsonObject marked) {
						if (HasError(marked)) {
							reportError(ErrorText(marked));
							return fail(instance, requestId, u"DELTA_READ_FAILED"_q);
						}
						for (const auto &value : seen) {
							const auto i = CoreMessages.find(value.toInt());
							if (i != CoreMessages.end() && i->value(u"fromId"_q).toInt() != 1) {
								i->insert(u"state"_q, 16);
							}
						}
						call(u"marknoticed_chat"_q, { accountId, chatId }, [=](QJsonObject noticed) {
							if (HasError(noticed)) {
								reportError(ErrorText(noticed));
								return fail(instance, requestId, u"DELTA_READ_FAILED"_q);
							}
							const auto boxed = MTPmessages_AffectedMessages(
								MTP_messages_affectedMessages(MTP_int(0), MTP_int(0)));
							this->reply(instance, requestId, [=](mtpBuffer &to) { boxed.write(to); });
						});
					});
				});
		};
		const auto chatId = chatForPeerUser(userId);
		if (chatId <= 0 && userId == kSelfUserId) {
			ensureSelfChat(runRead);
		} else {
			runRead(chatId);
		}
	}

	void pump() {
		if (_pumping) {
			return;
		}
		_pumping = true;
		const auto guard = _alive;
		_rpc->call(u"get_next_event"_q, {}, [=](QJsonObject reply) {
			if (guard.expired()) {
				return;
			}
			_pumping = false;
			if (HasError(reply)) {
				_connectivity = 1000;
				if (!_rpc->running()) return;
				QTimer::singleShot(1000, [=] {
					if (!guard.expired()) {
						pump();
					}
				});
				return;
			}
			handleEvent(reply.value(u"result"_q).toObject());
			pump();
		});
	}

	void handleEvent(const QJsonObject &envelope) {
		_profileActivity->handleEvent(envelope);
		const auto event = envelope.value(u"event"_q).toObject();
		const auto kind = event.value(u"kind"_q).toString();
		if (kind == u"AccountsChanged"_q || kind == u"AccountsItemChanged"_q) {
			refreshCachedProfiles();
		}
		if (kind == u"AccountsChanged"_q) {
			CleanupWebxdcStorage(_rpc);
		}
		const auto context = envelope.value(u"contextId"_q);
		if (const auto eventAccount = WebxdcPositiveId(context)) {
			if (kind == u"WebxdcInstanceDeleted"_q) {
				const auto msgId = WebxdcPositiveId(
					event.value(u"msgId"_q));
				NotifyWebxdcInstanceDeleted(
					*eventAccount,
					msgId.value_or(0));
			} else if (kind == u"ChatDeleted"_q) {
				NotifyWebxdcChatDeleted(*eventAccount, CoreEventChatId(event));
			}
		}
		if (kind == u"IncomingCall"_q
			|| kind == u"OutgoingCallAccepted"_q
			|| kind == u"IncomingCallAccepted"_q
			|| kind == u"CallEnded"_q) {
			const auto ctxId = (!context.isUndefined() && !context.isNull() && context.toInt() > 0)
				? context.toInt()
				: _accountId;
			HandleCoreCallEvent(ctxId, event);
			return;
		}
		if (!context.isUndefined()
			&& !context.isNull()
			&& context.toInt() != _accountId) {
			return;
		}
		const auto eventChat = CoreEventChatId(event);
		if (kind == u"WebxdcStatusUpdate"_q) {
			const auto msgId = event.value(u"msgId"_q).toInt();
			const auto serial = event.value(u"statusUpdateSerial"_q).toInt();
			if (msgId > 0) {
				NotifyWebxdcStatusUpdate(_accountId, msgId, serial);
				fetchWebxdcInfo(msgId, true);
			}
			return;
		}
		if (kind == u"WebxdcRealtimeData"_q) {
			const auto msgId = event.value(u"msgId"_q).toInt();
			if (msgId > 0) {
				NotifyWebxdcRealtimeData(_accountId, msgId, event.value(u"data"_q).toArray());
			}
			return;
		}
		if (kind == u"WebxdcInstanceDeleted"_q) {
			const auto msgId = event.value(u"msgId"_q).toInt();
			if (msgId > 0) {
				WebxdcInfos.remove(msgId);
				WebxdcIcons.remove(msgId);
				WebxdcFetching.remove(msgId);
				WebxdcIconFetching.remove(msgId);
				WebxdcIconWaiters.erase(msgId);
			}
			_reload.start();
			return;
		}
		if (kind == u"ChatDeleted"_q) {
			if (eventChat > 0) {
				_permissions->forget(_accountId, eventChat);
			}
		} else if (kind == u"ChatModified"_q
			|| kind == u"IncomingMsg"_q
			|| kind == u"MsgsChanged"_q
			|| kind == u"ChatlistItemChanged"_q) {
			if (eventChat > 0) {
				_permissions->refresh(_accountScope, _accountId, eventChat);
			} else {
				_permissions->refreshWatched(_accountScope, _accountId, _permissionFocus);
			}
		} else if (kind == u"ChatlistChanged"_q
			|| kind == u"ContactsChanged"_q) {
			_permissions->refreshWatched(_accountScope, _accountId, _permissionFocus);
		}
		if (kind == u"ConnectivityChanged"_q) {
			refreshConnectivity();
		}
		if (kind == u"SelfavatarChanged"_q
			|| (kind == u"ConfigSynced"_q
				&& event.value(u"key"_q).toString() == u"selfavatar"_q)) {
			loadSelfAvatar();
			refreshCachedProfiles();
		} else if (kind == u"ConfigSynced"_q
			&& event.value(u"key"_q).toString() == u"displayname"_q) {
			refreshCachedProfiles();
		}
		if (kind == u"MsgDeleted"_q) {
			const auto chatId = event.value(u"chatId"_q).toInt();
			const auto msgId = event.value(u"msgId"_q).toInt();
			if (chatId > 0 && msgId > 0) {
				markDeleted(msgId);
				const auto peerId = peerFromUser(UserId(peerUserForChat(chatId)));
				if (const auto item = _session->data().message(peerId, MsgId(msgId))) {
					item->destroy();
				}
			}
			_reload.start();
		}
		if (kind == u"IncomingMsg"_q
			|| kind == u"MsgsChanged"_q
			|| kind == u"ReactionsChanged"_q
			|| kind == u"IncomingReaction"_q
			|| kind == u"MsgRead"_q
			|| kind == u"MsgReadCountChanged"_q
			|| kind == u"MsgDelivered"_q
			|| kind == u"MsgFailed"_q) {
			const auto chatId = IncomingEventChatId(event);
			const auto msgId = IncomingEventMsgId(event);
			if (chatId > 0 && msgId > 0) {
				if (kind == u"IncomingMsg"_q) {
					onPerfIncomingMsg(chatId);
				} else if (kind == u"MsgsChanged"_q) {
					_messageChanges.changed(msgId);
				}
				addIncoming(chatId, msgId, IncomingEventKindFromName(kind));
			}
		}
		if (kind == u"IncomingMsg"_q
			|| kind == u"MsgsChanged"_q
			|| kind == u"MsgDelivered"_q
			|| kind == u"MsgFailed"_q
			|| kind == u"MsgRead"_q
			|| kind == u"MsgReadCountChanged"_q
			|| kind == u"MsgsNoticed"_q
			|| kind == u"ChatModified"_q
			|| kind == u"ChatlistItemChanged"_q) {
			if (eventChat > 0 && _dialogsLoaded) {
				_dirtyChats.insert(eventChat);
				if (!_partialReload.isActive()) {
					_partialReload.start();
				}
			} else {
				_reload.start();
			}
		} else if (kind == u"ChatlistChanged"_q) {
			if (!_dialogsLoaded) {
				if (!_fullLoadInFlight) {
					_reload.start();
				}
			} else if (!_fullLoadInFlight) {
				_chatlistDiffTimer.start();
			}
		}
	}

public:
	void fetchWebxdcInfo(int msgId, bool force = false) {
		if (msgId <= 0
			|| (!force && (WebxdcInfos.contains(msgId) || WebxdcFetching.contains(msgId)))) {
			return;
		}
		WebxdcFetching.insert(msgId);
		const auto guard = _alive;
		const auto epoch = _dialogsEpoch;
		const auto accountId = _accountId;
		call(
			u"get_webxdc_info"_q,
			{ accountId, msgId },
			[=](QJsonObject reply) {
				if (guard.expired() || epoch != _dialogsEpoch) {
					return;
				}
				WebxdcFetching.remove(msgId);
				if (HasError(reply)) {
					if (!WebxdcIconFetching.contains(msgId)) {
						WebxdcIconWaiters.erase(msgId);
					}
					return;
				}
				const auto info = reply.value(u"result"_q).toObject();
				WebxdcInfos.insert(msgId, info);
				const auto refreshItem = [=] {
					const auto data = CoreMessages.value(msgId);
					const auto chatId = data.value(u"chatId"_q).toInt();
					if (chatId <= 0) return;
					const auto userId = peerUserForChat(chatId);
					const auto peerId = peerFromUser(UserId(userId));
					if (const auto item = _session->data().message(peerId, MsgId(msgId))) {
						item->setText(TextWithEntities{
							FormatWebxdcCardText(
								info,
								data.value(u"fileName"_q).toString(),
								data.value(u"text"_q).toString()),
						});
						item->invalidateChatListEntry();
						_session->data().notifyItemDataChange(item);
						_session->data().requestItemViewRefresh(item);
						_session->data().sendHistoryChangeNotifications();
					}
				};
				refreshItem();
				const auto iconName = info.value(u"icon"_q).toString();
				if (WebxdcIconFetching.contains(msgId)) {
					return;
				} else if (!iconName.isEmpty() && !WebxdcIcons.contains(msgId)) {
					WebxdcIconFetching.insert(msgId);
					call(
						u"get_webxdc_blob"_q,
						{ accountId, msgId, iconName },
						[=](QJsonObject blobReply) {
							if (guard.expired() || epoch != _dialogsEpoch) {
								return;
							}
							WebxdcIconFetching.remove(msgId);
							auto waiters = WebxdcIconWaiters.extract(msgId);
							if (HasError(blobReply)) {
								return;
							}
							const auto raw = QByteArray::fromBase64(
								blobReply.value(u"result"_q).toString().toLatin1());
							if (raw.isEmpty() || raw.size() > 1024 * 1024) {
								return;
							}
							const auto ext = QFileInfo(iconName).suffix().toLower();
							const auto iconPath = QDir::tempPath()
								+ u"/deltagram-webxdc-icon-%1-%2.%3"_q
									.arg(accountId)
									.arg(msgId)
									.arg(ext.isEmpty() ? u"png"_q : ext);
							QFile f(iconPath);
							if (f.open(QIODevice::WriteOnly)) {
								f.write(raw);
								f.close();
								WebxdcIcons.insert(msgId, iconPath);
								if (!waiters.empty()) {
									for (const auto &id : waiters.mapped()) {
										if (const auto item = _session->data().message(id)) {
											_session->data().requestItemViewRefresh(item);
										}
									}
									_session->data().sendHistoryChangeNotifications();
								}
								const auto data = CoreMessages.value(msgId);
								const auto chatId = data.value(u"chatId"_q).toInt();
								if (chatId > 0) {
									addIncoming(chatId, msgId);
								}
							}
						});
				} else {
					WebxdcIconWaiters.erase(msgId);
				}
			});
	}

private:
	void addSentMessage(int chatId, int msgId, Fn<void()> done) {
		const auto userId = peerUserForChat(chatId);
		const auto peerId = peerFromUser(UserId(userId));
		const auto guard = _alive;
		const auto epoch = _dialogsEpoch;
		fetchMessage(msgId, [=](QJsonObject one) {
			if (guard.expired() || epoch != _dialogsEpoch) {
				return;
			}
			if (!HasError(one) && !_deletedMessages.contains(msgId)) {
				const auto data = one.value(u"result"_q).toObject();
				if (CoreJsonIdMatches(data, uint64(msgId))
					&& data.value(u"chatId"_q).toInt() == chatId
					&& data.value(u"state"_q).toInt() != 19) {
					const auto built = MessageFromJson(userId, data);
					const auto cachedName = (userId == kSelfUserId)
						? _selfName
						: _names.value(chatId);
					_session->data().processUsers(MTP_vector<MTPUser>(
						QVector<MTPUser>{ MakeUser(
							userId,
							cachedName,
							userId == kSelfUserId,
							_avatars.value(chatId)) }));
					const auto history = _session->data().history(peerId);
					const auto existing = _session->data().message(peerId, MsgId(msgId));
					auto branch = 0;
					if (existing && existing->mainView()) {
						branch = 1;
						if (built.type() == mtpc_message) {
							existing->updateReactions(built.c_message().vreactions());
							_session->data().updateExistingMessage(built.c_message());
						}
						ApplyMessageData(existing);
						_session->data().notifyItemDataChange(existing);
						_session->data().requestItemViewRefresh(existing);
					} else if (history->loadedAtBottom()
						&& (!history->isEmpty() || history->loadedAtTop())) {
						branch = 2;
						history->addNewerSlice(QVector<MTPMessage>{ built });
						if (const auto item = _session->data().message(peerId, MsgId(msgId))) {
							ApplyMessageData(item);
						}
					} else {
						branch = 3;
						_session->data().processMessages(
							QVector<MTPMessage>{ built },
							::NewMessageType::Existing);
						if (const auto item = _session->data().message(peerId, MsgId(msgId))) {
							ApplyMessageData(item);
						}
					}
					LOG(("Delta: addSent chat=%1 msg=%2 bot=%3 top=%4 empty=%5 br=%6")
						.arg(chatId)
						.arg(msgId)
						.arg(history->loadedAtBottom() ? 1 : 0)
						.arg(history->loadedAtTop() ? 1 : 0)
						.arg(history->isEmpty() ? 1 : 0)
						.arg(branch));
					_session->data().sendHistoryChangeNotifications();
				}
			}
			if (done) done();
		});
	}

	void syncBottom(int chatId) {
		if (chatId <= 0) return;
		const auto userId = peerUserForChat(chatId);
		const auto peerId = peerFromUser(UserId(userId));
		const auto guard = _alive;
		const auto epoch = _dialogsEpoch;
		const auto accountId = _accountId;
		call(
			u"get_message_ids"_q,
			{ accountId, chatId, false, false },
			[=](QJsonObject reply) {
				if (guard.expired() || epoch != _dialogsEpoch || HasError(reply)) {
					return;
				}
				const auto history = _session->data().historyLoaded(peerId);
				if (!history
					|| !history->loadedAtBottom()
					|| (history->isEmpty() && !history->loadedAtTop())) {
					return;
				}
				auto rawIds = std::vector<int>();
				for (const auto &value : reply.value(u"result"_q).toArray()) {
					const auto id = value.toInt();
					if (id > 0) rawIds.push_back(id);
				}
				const auto tail = history->isEmpty()
					? CoreHistoryEmptyTailToAppend(
						rawIds,
						[&](int id) { return _deletedMessages.contains(id); })
					: CoreHistoryTailToAppend(
						rawIds,
						[&](int id) {
							const auto item = _session->data().message(peerId, MsgId(id));
							return item && item->mainView();
						},
						[&](int id) { return _deletedMessages.contains(id); });
				LOG(("Delta: syncBottom chat=%1 raw=%2 tail=%3 empty=%4")
					.arg(chatId)
					.arg(int(rawIds.size()))
					.arg(tail ? int(tail->size()) : -1)
					.arg(history->isEmpty() ? 1 : 0));
				if (!tail) {
					if (!rawIds.empty()) {
						history->setNotLoadedAtBottom();
					}
					return;
				}
				if (tail->empty()) {
					return;
				}
				QJsonArray batchIds;
				for (const auto id : *tail) {
					batchIds.append(id);
				}
				const auto asked = _messageChanges.now();
				call(
					u"get_messages"_q,
					{ accountId, batchIds },
					[=, missing = *tail](QJsonObject batchReply) {
						if (guard.expired() || epoch != _dialogsEpoch || HasError(batchReply)) {
							return;
						}
						const auto currentHistory = _session->data().historyLoaded(peerId);
						if (!currentHistory || !currentHistory->loadedAtBottom()) {
							return;
						}
						const auto map = batchReply.value(u"result"_q).toObject();
						// addNewerSlice expects newest-first order.
						auto newestFirst = QVector<MTPMessage>();
						auto addedIds = std::vector<int>();
						for (auto i = missing.size(); i != 0; --i) {
							const auto msgId = missing[i - 1];
							if (_deletedMessages.contains(msgId)) continue;
							const auto existing = _session->data().message(peerId, MsgId(msgId));
							if (existing && existing->mainView()) continue;
							const auto one = map.value(QString::number(msgId)).toObject();
							if (one.value(u"kind"_q).toString() != u"message"_q) continue;
							newestFirst.push_back(buildMessageFromJson(userId, one));
							addedIds.push_back(msgId);
						}
						if (newestFirst.isEmpty()) {
							return;
						}
						currentHistory->addNewerSlice(newestFirst);
						for (const auto msgId : addedIds) {
							if (const auto item = _session->data().message(peerId, MsgId(msgId))) {
								ApplyMessageData(item);
							}
							if (_messageChanges.changedSince(msgId, asked)) {
								addIncoming(chatId, msgId);
							}
						}
						_session->data().sendHistoryChangeNotifications();
					});
			});
	}

	void addIncoming(
			int chatId,
			int msgId,
			IncomingEventKind origin = IncomingEventKind::Existing) {
		if (_selfChat <= 0) {
			const auto guard = _alive;
			const auto epoch = _dialogsEpoch;
			ensureSelfChat([=](int) {
				if (!guard.expired() && epoch == _dialogsEpoch) {
					addIncomingResolved(chatId, msgId, origin);
				}
			});
			return;
		}
		addIncomingResolved(chatId, msgId, origin);
	}

	void addIncomingResolved(
			int chatId,
			int msgId,
			IncomingEventKind origin) {
		const auto userId = peerUserForChat(chatId);
		const auto peerId = peerFromUser(UserId(userId));
		const auto guard = _alive;
		const auto load = [=] {
			const auto asked = _messageChanges.now();
			fetchMessage(
				msgId,
				[=](QJsonObject one) {
					if (guard.expired() || HasError(one)) {
						return;
					}
					if (origin == IncomingEventKind::Existing
						&& _messageChanges.changedSince(msgId, asked)) {
						// Every change is followed by a read of its own.
						return;
					}
					const auto data = one.value(u"result"_q).toObject();
					const auto decision = ClassifyIncomingMessage(
						origin,
						chatId,
						msgId,
						data);
					if (decision == IncomingApplyKind::Skip) {
						return;
					}
					const auto built = MessageFromJson(userId, data);
					const auto existing = _session->data().message(peerId, MsgId(msgId));
					if (existing && built.type() == mtpc_message) {
						existing->updateReactions(built.c_message().vreactions());
					}
					if (existing && existing->mainView()) {
						auto hasPhoto = false;
						if (built.type() == mtpc_message) {
							const auto media = built.c_message().vmedia();
							hasPhoto = media
								&& (media->type() == mtpc_messageMediaPhoto
									|| media->type() == mtpc_messageMediaDocument);
						}
						if (IncomingExistingTextFastPath(decision, hasPhoto)) {
							if (built.type() == mtpc_message
								&& !existing->isService()) {
								existing->setText(TextWithEntities{
									qs(built.c_message().vmessage()),
								});
								existing->invalidateChatListEntry();
								_session->data().notifyItemDataChange(existing);
								_session->data().updateDependentMessages(existing);
								_session->data().requestItemViewRefresh(existing);
							}
							// Native file/video presentation owns its real caption. Apply
							// it after the fallback text used by the donor text adapter.
							ApplyMessageData(existing);
							return;
						}
						if (decision == IncomingApplyKind::Existing
							&& hasPhoto
							&& built.type() == mtpc_message) {
							// processMessages(Existing) skips applySentMessage.
							_session->data().updateExistingMessage(
								built.c_message());
							ApplyMessageData(existing);
							_session->data().sendHistoryChangeNotifications();
							return;
						}
					}
					const auto apply = [=](bool notify, const QString &name) {
						if (_deletedMessages.contains(msgId)) return;
						_session->data().processUsers(MTP_vector<MTPUser>(
							QVector<MTPUser>{ MakeUser(
								userId,
								name,
								userId == kSelfUserId,
								_avatars.value(chatId)) }));
						const auto history = _session->data().history(peerId);
						const auto currentItem = _session->data().message(peerId, MsgId(msgId));
						if (currentItem && currentItem->mainView()) {
							// Already attached in blocks: update in place instead of
							// passing Unread (which detaches mainView when !loadedAtBottom).
							if (built.type() == mtpc_message) {
								_session->data().updateExistingMessage(built.c_message());
							}
							ApplyMessageData(currentItem);
							_session->data().notifyItemDataChange(currentItem);
							_session->data().requestItemViewRefresh(currentItem);
						} else if (notify
							&& (!history->loadedAtBottom()
								|| !history->isEmpty()
								|| history->loadedAtTop())) {
							_session->data().processMessages(
								QVector<MTPMessage>{ built },
								::NewMessageType::Unread);
							if (const auto item = _session->data().message(peerId, MsgId(msgId))) {
								ApplyMessageData(item);
							}
						} else {
							if (currentItem && built.type() == mtpc_message) {
								// processMessages(Existing) keeps its old text.
								_session->data().updateExistingMessage(built.c_message());
							}
							_session->data().processMessages(
								QVector<MTPMessage>{ built },
								::NewMessageType::Existing);
							if (const auto item = _session->data().message(peerId, MsgId(msgId))) {
								ApplyMessageData(item);
							}
							if (history->loadedAtBottom()
								&& (!history->isEmpty() || history->loadedAtTop())) {
								// Sync strictly newer messages in Core's authoritative order
								// rather than appending an arbitrary event ID to the bottom.
								syncBottom(chatId);
							}
						}
						_session->data().sendHistoryChangeNotifications();
					};
					const auto cachedName = (userId == kSelfUserId)
						? _selfName
						: _names.value(chatId);
					if (decision != IncomingApplyKind::Unread) {
						apply(false, cachedName);
						return;
					}
					const auto afterName = [=](QString name) {
						if (!IncomingNameUsable(name)) {
							reportError(kIncomingNameUnavailable);
							apply(false, cachedName);
							return;
						}
						if (userId != kSelfUserId) {
							_names.insert(chatId, name);
						}
						ReadCoreChatMute([rpc = _rpc](QString method, QJsonArray params, DeltaRpc::Callback done) {
							rpc->call(method, params, std::move(done));
						}, _accountScope, _accountId, chatId, [=](std::optional<bool> muted) {
							if (muted) {
								const auto history = _session->data().history(peerId);
								history->owner().notifySettings().applyBackendMute(history->peer, *muted);
							} else {
								reportError(u"The message arrived, but its notification setting could not be checked."_q);
							}
							apply(muted.has_value(), name);
						});
					};
					if (IncomingNameUsable(cachedName)) {
						afterName(cachedName);
						return;
					}
					ReadIncomingChatName(
						[rpc = _rpc](QString method, QJsonArray params, DeltaRpc::Callback done) {
							rpc->call(method, params, std::move(done));
						},
						_accountScope,
						_accountId,
						chatId,
						[=](QString name) {
							if (!guard.expired()) {
								afterName(std::move(name));
							}
						});
				});
		};
		if (_session->data().message(peerId, MsgId(msgId))) {
			load();
		} else {
			CheckMessageVisibility(_rpc, _accountScope, _accountId, chatId, msgId,
				[=](bool visible) {
					if (visible && !_deletedMessages.contains(msgId)) load();
				});
		}
	}

	void loadDialogs() {
		const auto guard = _alive;
		const auto epoch = _dialogsEpoch;
		const auto revision = ++_dialogsRevision;
		_fullLoadInFlight = true;
		if (!_selfChat) {
			ensureSelfChat();
		}
		struct FetchState {
			QJsonArray normalIds;
			QJsonArray archivedIds;
			int remaining = 2;
			bool failed = false;
		};
		const auto fetch = std::make_shared<FetchState>();
		const auto onList = [=](bool archived, QJsonObject reply) {
			if (guard.expired()
				|| epoch != _dialogsEpoch
				|| revision != _dialogsRevision) {
				return;
			}
			if (HasError(reply) || !reply.value(u"result"_q).isArray()) {
				fetch->failed = true;
			} else {
				const auto ids = reply.value(u"result"_q).toArray();
				for (const auto &id : ids) {
					if (!id.isDouble() || id.toInt() <= 0 || id.toDouble() != id.toInt()) {
						fetch->failed = true;
						break;
					}
				}
				if (!fetch->failed) {
					if (archived) {
						fetch->archivedIds = ids;
					} else {
						fetch->normalIds = ids;
					}
				}
			}
			if (--fetch->remaining != 0 || fetch->failed) {
				if (fetch->remaining == 0) {
					_fullLoadInFlight = false;
					_session->api().setInitialDialogs(
						ApiWrap::InitialDialogs::FirstPage);
				}
				return;
			}
			auto combined = QJsonArray();
			auto seen = QSet<int>();
			auto archivedSet = QSet<int>();
			auto remainingNormal = QJsonArray();
			auto remainingArchived = QJsonArray();
			constexpr auto kFirstPageNormal = 18;
			constexpr auto kFirstPageArchived = 2;
			auto firstNormalCount = 0;
			auto firstArchivedCount = 0;
			for (const auto &id : fetch->normalIds) {
				const auto chatId = id.toInt();
				if (!seen.contains(chatId)) {
					seen.insert(chatId);
					if (firstNormalCount < kFirstPageNormal) {
						combined.append(id);
						++firstNormalCount;
					} else {
						remainingNormal.append(id);
					}
				}
			}
			for (const auto &id : fetch->archivedIds) {
				const auto chatId = id.toInt();
				archivedSet.insert(chatId);
				if (!seen.contains(chatId)) {
					seen.insert(chatId);
					if (firstArchivedCount < kFirstPageArchived) {
						combined.append(id);
						++firstArchivedCount;
					} else {
						remainingArchived.append(id);
					}
				}
			}
			const auto firstChunkCount = std::max(1, firstNormalCount + firstArchivedCount);
			for (const auto &id : remainingNormal) {
				combined.append(id);
			}
			for (const auto &id : remainingArchived) {
				combined.append(id);
			}
			if (combined.isEmpty()) {
				_fullLoadInFlight = false;
				applyItems(combined, QJsonObject(), archivedSet, revision, false);
				_session->api().setInitialDialogs(
					ApiWrap::InitialDialogs::FirstPage);
				return;
			}
			_archivedChats = archivedSet;
			// Progressive chunked loading: Stage 1 loads the top visible chats
			// AND the initial archived chats in the very first chunk so the
			// Archived chats row and top chats appear together with no jump.
			struct ChunkLoader {
				QJsonArray allIds;
				QSet<int> archivedSet;
				int firstChunkSize = 20;
				int offset = 0;
				crl::time startedAt = 0;
			};
			const auto loader = std::make_shared<ChunkLoader>();
			loader->allIds = combined;
			loader->archivedSet = archivedSet;
			loader->firstChunkSize = firstChunkCount;
			loader->startedAt = crl::now();
			auto nextChunk = std::make_shared<Fn<void()>>();
			*nextChunk = [=] {
				if (guard.expired() || epoch != _dialogsEpoch || revision != _dialogsRevision) {
					return;
				}
				const auto total = int(loader->allIds.size());
				const auto chunkSize = (loader->offset == 0) ? loader->firstChunkSize : 20;
				const auto end = std::min(loader->offset + chunkSize, total);
				QJsonArray slice;
				for (auto i = loader->offset; i < end; ++i) {
					slice.append(loader->allIds[i]);
				}
				const auto isFirst = (loader->offset == 0);
				const auto isLast = (end >= total);
				loader->offset = end;
				call(
					u"get_chatlist_items_by_entries"_q,
					{ _accountId, slice },
					[=](QJsonObject items) {
						if (guard.expired()
							|| epoch != _dialogsEpoch
							|| revision != _dialogsRevision
							|| HasError(items)) {
							if (epoch == _dialogsEpoch && revision == _dialogsRevision) {
								_fullLoadInFlight = false;
								_session->api().setInitialDialogs(
									ApiWrap::InitialDialogs::FirstPage);
							}
							return;
						}
						if (!items.value(u"result"_q).isObject()) {
							_fullLoadInFlight = false;
							_session->api().setInitialDialogs(
								ApiWrap::InitialDialogs::FirstPage);
							return;
						}
						applyItems(
							slice,
							items.value(u"result"_q).toObject(),
							loader->archivedSet,
							revision,
							true,
							isLast ? loader->allIds : QJsonArray());
						if (isFirst) {
							LOG(("Delta: perf dialogsFirstChunk=%1ms totalChats=%2")
								.arg(crl::now() - loader->startedAt)
								.arg(total));
							_dialogsLoaded = true;
							startCaptionTest();
							_session->api().setInitialDialogs(
								ApiWrap::InitialDialogs::FirstPage);
						}
						if (isLast) {
							LOG(("Delta: perf dialogsAllChunks=%1ms totalChats=%2")
								.arg(crl::now() - loader->startedAt)
								.arg(total));
							_fullLoadInFlight = false;
						} else {
							QTimer::singleShot(10, QCoreApplication::instance(), [=] {
								(*nextChunk)();
							});
						}
					});
			};
			(*nextChunk)();
		};
		// DC_GCL_NO_SPECIALS (2) for normal chats, DC_GCL_ARCHIVED_ONLY (1) for archived chats.
		call(
			u"get_chatlist_entries"_q,
			{ _accountId, 2, QJsonValue::Null, QJsonValue::Null },
			[=](QJsonObject reply) { onList(false, std::move(reply)); });
		call(
			u"get_chatlist_entries"_q,
			{ _accountId, 1, QJsonValue::Null, QJsonValue::Null },
			[=](QJsonObject reply) { onList(true, std::move(reply)); });
	}

	struct Entry {
		int chatId = 0;
		QString name;
		int lastMessageId = 0;
		std::optional<QString> summaryText;
		int fresh = 0;
		int firstUnread = 0;
		bool pinned = false;
		bool archived = false;
		bool muted = false;
		bool muteKnown = false;
		bool selfTalk = false;
		QString avatar;
		QString bio;
		bool bioKnown = false;
		int contactId = 0;
		bool group = false;
		bool channel = false;
		QJsonObject draft;
		bool previewFailed = false;
		bool outboxRead = true;
	};

	void ensureChatMetadata(int chatId) {
		if (chatId <= 0 || _metadataFetched.contains(chatId)) {
			return;
		}
		_metadataFetched.insert(chatId);
		const auto guard = _alive;
		const auto epoch = _dialogsEpoch;
		const auto accountId = _accountId;
		const auto contactId = _chatContacts.value(chatId);
		const auto kind = _chatKinds.value(chatId);
		if (kind == u"Group"_q) {
			call(u"get_full_chat_by_id"_q, { accountId, chatId },
				[=](QJsonObject one) {
					if (guard.expired() || epoch != _dialogsEpoch || HasError(one)) return;
					const auto chat = one.value(u"result"_q).toObject();
					const auto count = int(chat.value(u"contactIds"_q).toArray().size());
					if (count > 0) {
						GroupMemberCounts.insert(uint64(chatId), count);
						if (const auto peer = _session->data().peerLoaded(
								peerFromUser(UserId(peerUserForChat(chatId))))) {
							_session->changes().peerUpdated(
								peer,
								Data::PeerUpdate::Flag::OnlineStatus);
						}
					}
				});
		} else if (kind == u"OutBroadcast"_q || kind == u"InBroadcast"_q) {
			channelRequest(chatId, u"get_full_chat_by_id"_q, {}, [](QJsonValue, QString) {});
		} else if (contactId > 1) {
			const auto userId = peerUserForChat(chatId);
			call(u"get_contact"_q, { accountId, contactId },
				[=](QJsonObject one) {
					if (guard.expired() || epoch != _dialogsEpoch || HasError(one)) return;
					const auto contact = one.value(u"result"_q).toObject();
					const auto status = contact.value(u"status"_q).toString().trimmed();
					const auto address = contact.value(u"address"_q).toString();
					const auto image = contact.value(u"profileImage"_q).toString();
					if (!GlobalSystemUsers.contains(uint64(chatId)) && contactId != 5) {
						RememberSubtitle(
							userId,
							contact.value(u"lastSeen"_q).toVariant().toLongLong(),
							!status.isEmpty() ? status : address);
						if (const auto peer = _session->data().peerLoaded(
								peerFromUser(UserId(userId)))) {
							peer->setAbout(status);
						}
					}
					if (!image.isEmpty() && _avatars.value(chatId) != image) {
						_avatars.insert(chatId, image);
						const auto name = contact.value(u"displayName"_q).toString();
						_session->data().processUsers(MTP_vector<MTPUser>(
							QVector<MTPUser>{ MakeUser(
								userId,
								name.isEmpty() ? _names.value(chatId) : name,
								false,
								image) }));
					}
				});
		}
	}

	void diffChatlistEntries() {
		if (!_dialogsLoaded || _fullLoadInFlight) {
			return;
		}
		const auto guard = _alive;
		const auto epoch = _dialogsEpoch;
		const auto accountId = _accountId;
		struct DiffFetch {
			QJsonArray normalIds;
			QJsonArray archivedIds;
			int remaining = 2;
			bool failed = false;
		};
		const auto fetch = std::make_shared<DiffFetch>();
		const auto onList = [=](bool archived, QJsonObject reply) {
			if (guard.expired() || epoch != _dialogsEpoch || _fullLoadInFlight) return;
			if (HasError(reply) || !reply.value(u"result"_q).isArray()) {
				fetch->failed = true;
			} else if (archived) {
				fetch->archivedIds = reply.value(u"result"_q).toArray();
			} else {
				fetch->normalIds = reply.value(u"result"_q).toArray();
			}
			if (--fetch->remaining != 0 || fetch->failed) return;
			QSet<int> newNormal;
			QSet<int> newArchived;
			QSet<int> allNow;
			for (const auto &v : fetch->normalIds) {
				const auto id = v.toInt();
				if (id > 0) { newNormal.insert(id); allNow.insert(id); }
			}
			for (const auto &v : fetch->archivedIds) {
				const auto id = v.toInt();
				if (id > 0) { newArchived.insert(id); allNow.insert(id); }
			}
			// Remove any chats that disappeared from Core's chatlist
			auto &owner = _session->data();
			auto removed = QSet<int>();
			for (const auto oldId : _knownListedChats) {
				if (!allNow.contains(oldId)) {
					removed.insert(oldId);
					if (const auto h = owner.historyLoaded(peerFromUser(UserId(peerUserForChat(oldId))))) {
						owner.removeChatListEntry(h);
						h->clearFolder();
					}
				}
			}
			for (const auto oldId : removed) {
				_knownListedChats.remove(oldId);
				_chatListSummaries.erase(peerFromUser(UserId(peerUserForChat(oldId))));
			}
			// Queue only brand-new chats or chats whose archived status flipped
			for (const auto id : allNow) {
				const auto wasArchived = _archivedChats.contains(id);
				const auto nowArchived = newArchived.contains(id);
				if (!_knownListedChats.contains(id) || wasArchived != nowArchived) {
					_dirtyChats.insert(id);
				}
			}
			_archivedChats = newArchived;
			if (!_dirtyChats.isEmpty() && !_partialReload.isActive()) {
				_partialReload.start();
			}
		};
		call(u"get_chatlist_entries"_q, { accountId, 2, QJsonValue::Null, QJsonValue::Null },
			[=](QJsonObject reply) { onList(false, std::move(reply)); });
		call(u"get_chatlist_entries"_q, { accountId, 1, QJsonValue::Null, QJsonValue::Null },
			[=](QJsonObject reply) { onList(true, std::move(reply)); });
	}

	void reloadDirtyChats() {
		if (_dirtyChats.isEmpty() || !_dialogsLoaded) {
			return;
		}
		auto batchIds = QJsonArray();
		for (const auto chatId : _dirtyChats) {
			if (chatId > 0) batchIds.append(chatId);
		}
		_dirtyChats.clear();
		if (batchIds.isEmpty()) {
			return;
		}
		const auto guard = _alive;
		const auto epoch = _dialogsEpoch;
		const auto accountId = _accountId;
		call(
			u"get_chatlist_items_by_entries"_q,
			{ accountId, batchIds },
			[=](QJsonObject items) {
				if (guard.expired() || epoch != _dialogsEpoch || HasError(items)) {
					return;
				}
				const auto map = items.value(u"result"_q).toObject();
				applyItems(batchIds, map, _archivedChats, _dialogsRevision, true);
			});
	}

	void applyItems(
			const QJsonArray &ids,
			const QJsonObject &map,
			const QSet<int> &archivedIds,
			uint64 revision,
			bool partial = false,
			const QJsonArray &fullListedIds = QJsonArray()) {
		const auto epoch = _dialogsEpoch;
		if (!partial) {
			_archivedChats = archivedIds;
		}
		struct State {
			std::vector<Entry> entries;
			QHash<int, int> indexByChat;
			std::vector<MTPMessage> messages;
			int remaining = 0;
		};
		const auto state = std::make_shared<State>();
		state->entries.reserve(ids.size());
		std::vector<int> draftChats;
		for (const auto &idValue : ids) {
			const auto item = map.value(
				QString::number(idValue.toInt())).toObject();
			const auto kind = item.value(u"kind"_q).toString();
			if (kind == u"ArchiveLink"_q) continue;
			if (kind != u"ChatListItem"_q || item.value(u"id"_q) != idValue) continue;
			auto entry = Entry();
			entry.chatId = item.value(u"id"_q).toInt();
			entry.name = item.value(u"name"_q).toString();
			entry.lastMessageId = item.value(u"lastMessageId"_q).toInt();
			entry.fresh = item.value(u"freshMessageCounter"_q).toInt();
			entry.pinned = item.value(u"isPinned"_q).toBool();
			entry.archived = archivedIds.contains(entry.chatId);
			entry.muted = item.value(u"isMuted"_q).toBool();
			entry.muteKnown = item.value(u"isMuted"_q).isBool();
			entry.selfTalk = item.value(u"isSelfTalk"_q).toBool();
			entry.avatar = item.value(u"avatarPath"_q).toString();
			entry.contactId = item.value(u"dmChatContact"_q).toInt();
			const auto type = item.value(u"chatType"_q).toString();
			RememberCoreChat(uint64(entry.chatId), item);
			_chatContacts.insert(entry.chatId, entry.contactId);
			_chatKinds.insert(entry.chatId, type);
			entry.group = (type == u"Group"_q);
			entry.channel = (type == u"OutBroadcast"_q || type == u"InBroadcast"_q);
			if (entry.channel) {
				auto &info = ChannelInfos[entry.chatId];
				info.insert(u"chatType"_q, type);
				info.insert(u"name"_q, entry.name);
			}
			if (entry.selfTalk) {
				_selfChat = entry.chatId;
				_permissions->ensure(_accountScope, _accountId, entry.chatId);
			}
			_names.insert(entry.chatId, entry.name);
			_avatars.insert(entry.chatId, entry.avatar);
			const auto idx = int(state->entries.size());
			state->indexByChat.insert(entry.chatId, idx);
			if (entry.lastMessageId > 0) {
				const auto summaryStatus = item.value(u"summaryStatus"_q).toInt();
				if (summaryStatus == 19) {
					draftChats.push_back(entry.chatId);
				} else {
					entry.summaryText = item.value(u"lastMessageType"_q).toString() == u"Call"_q
						? QString()
						: SummaryTextFromChatListItem(item);
					if (summaryStatus >= 20 && summaryStatus <= 28) {
						const auto prevStatus = CoreSummaryStatuses.value(entry.lastMessageId);
						CoreSummaryStatuses.insert(entry.lastMessageId, summaryStatus);
						if (auto it = CoreMessages.find(entry.lastMessageId);
								it != CoreMessages.end()
								&& (!it->contains(u"fromId"_q)
									|| it->value(u"fromId"_q).toInt() == 1)) {
							it->insert(u"state"_q, summaryStatus);
						}
						entry.outboxRead = (summaryStatus == 28)
							|| (summaryStatus == 26 && CoreReadReceipts.value(entry.lastMessageId) > 0);
						if (prevStatus != summaryStatus) {
							const auto peerId = peerFromUser(UserId(peerUserForChat(entry.chatId)));
							if (const auto history = _session->data().historyLoaded(peerId)) {
								history->updateChatListEntry();
							}
						}
					}
					const auto peerId = peerFromUser(UserId(peerUserForChat(entry.chatId)));
					const auto existing = _session->data().message(peerId, MsgId(entry.lastMessageId));
					if (!existing) {
						state->messages.push_back(
							MakePreviewMessageFromChatListItem(peerUserForChat(entry.chatId), item));
					}
				}
			}
			state->entries.push_back(std::move(entry));
		}
		_session->data().contactsLoaded() = true;
		if (!partial || !fullListedIds.isEmpty()) {
			ChannelRevision = ChannelRevision.current() + 1;
		}
		if (draftChats.empty()) {
			finishItems(state->entries, state->messages,
				!fullListedIds.isEmpty() ? fullListedIds : ids,
				revision, partial && fullListedIds.isEmpty());
			return;
		}
		const auto guard = _alive;
		state->remaining = int(draftChats.size());
		for (const auto chatId : draftChats) {
			const auto finishDraftPreview = [=](QJsonObject one) {
				if (guard.expired() || epoch != _dialogsEpoch
					|| (!partial && revision != _dialogsRevision)) return;
				const auto failed = HasError(one);
				const auto message = one.value(u"result"_q).toObject();
				const auto id = (!failed && message.value(u"state"_q).toInt() != 19)
					? message.value(u"id"_q).toInt() : 0;
				if (const auto it = state->indexByChat.find(chatId); it != state->indexByChat.end()) {
					state->entries[*it].lastMessageId = id;
					state->entries[*it].previewFailed = failed;
					if (id) {
						const auto st = message.value(u"state"_q).toInt();
						const auto isOut = (message.value(u"fromId"_q).toInt() == 1);
						state->entries[*it].outboxRead = !isOut
							|| (st == 28)
							|| (st == 26 && CoreReadReceipts.value(id) > 0);
					}
				}
				if (id) {
					state->messages.push_back(MessageFromJson(peerUserForChat(chatId), message));
				}
				if (--state->remaining == 0) {
					finishItems(state->entries, state->messages,
						!fullListedIds.isEmpty() ? fullListedIds : ids,
						revision, partial && fullListedIds.isEmpty());
				}
			};
			call(u"get_draft"_q, { _accountId, chatId }, [=](QJsonObject draftReply) {
				if (guard.expired() || epoch != _dialogsEpoch
					|| (!partial && revision != _dialogsRevision)) return;
				if (!HasError(draftReply)) {
					if (const auto it = state->indexByChat.find(chatId); it != state->indexByChat.end()) {
						state->entries[*it].draft = draftReply.value(u"result"_q).toObject();
					}
				}
				call(u"get_message_ids"_q, { _accountId, chatId, false, false },
					[=](QJsonObject history) {
						if (guard.expired() || epoch != _dialogsEpoch
							|| (!partial && revision != _dialogsRevision)) return;
						if (HasError(history)) {
							finishDraftPreview(history);
							return;
						}
						const auto histIds = history.value(u"result"_q).toArray();
						if (histIds.empty()) finishDraftPreview({});
						else fetchMessage(histIds.last().toInt(), finishDraftPreview);
					});
			});
		}
	}

	// Test only, never merge.
	void startCaptionTest() {
		static auto started = false;
		const auto path = qEnvironmentVariable("DG_CT_CMD");
		if (started || path.isEmpty()) return;
		started = true;
		const auto guard = _alive;
		const auto log = [=](const QString &line) {
			auto f = QFile(path + u".log"_q);
			if (f.open(QIODevice::Append)) {
				f.write((QString::number(QDateTime::currentMSecsSinceEpoch()) + ' ' + line + '\n').toUtf8());
			}
		};
		const auto inList = [=](HistoryItem *item, Storage::SharedMediaType type) {
			const auto found = _session->storage().snapshot(
				Storage::SharedMediaQuery(Storage::SharedMediaKey(
					item->history()->peer->id,
					MsgId(0),
					PeerId(0),
					type,
					item->id), 50, 50));
			return found.messageIds.contains(item->id) ? 1 : 0;
		};
		const auto timer = new QTimer(qApp);
		const auto seen = std::make_shared<QHash<QString, QString>>();
		const auto position = std::make_shared<qint64>(0);
		QObject::connect(timer, &QTimer::timeout, qApp, [=] {
			if (guard.expired()) return;
			auto f = QFile(path);
			if (f.open(QIODevice::ReadOnly) && f.seek(*position)) {
				const auto all = f.readAll();
				const auto end = all.lastIndexOf('\n') + 1;
				for (const auto &line : all.left(end).split('\n')) {
					if (line.trimmed().isEmpty()) continue;
					const auto c = QJsonDocument::fromJson(line).object();
					const auto chat = c.value(u"chat"_q).toInt();
					const auto msg = c.value(u"msg"_q).toInt();
					const auto peer = peerFromUser(UserId(peerUserForChat(chat)));
					const auto op = c.value(u"op"_q).toString();
					if (op == u"open"_q) {
						for (const auto &window : _session->windows()) {
							window->showPeerHistory(peer);
						}
					} else if (op == u"watch"_q) {
						seen->insert(u"%1 %2"_q.arg(peer.value).arg(msg), QString());
					} else if (op == u"edit"_q) {
						const auto item = _session->data().message(peer, MsgId(msg));
						if (!item) {
							log(u"edit %1 no item"_q.arg(msg));
							continue;
						}
						log(u"edit %1 start allowed=%2 media=%3"_q.arg(msg).arg(item->allowsEdit(0) ? 1 : 0).arg(item->allowsEditMedia() ? 1 : 0));
						Api::EditTextMessage(
							item,
							TextWithEntities{ c.value(u"text"_q).toString() },
							Data::WebPageDraft(),
							Api::SendOptions(),
							[=](mtpRequestId) { log(u"edit %1 done"_q.arg(msg)); },
							[=](const QString &error, mtpRequestId) {
								log(u"edit %1 fail %2"_q.arg(msg).arg(error));
							},
							false);
					}
				}
				*position += end;
			}
			for (auto i = seen->begin(); i != seen->end(); ++i) {
				const auto parts = i.key().split(' ');
				const auto item = _session->data().message(
					PeerId(PeerIdHelper{ parts[0].toULongLong() }),
					MsgId(parts[1].toInt()));
				const auto media = item ? item->media() : nullptr;
				const auto now = !item
					? u"none"_q
					: u"media=%1 view=%2 edited=%3 link=%4 text=%5"_q
						.arg(!media ? u"NONE"_q : media->photo()
							? u"photo%1"_q.arg(media->photo()->id)
							: media->document()
							? u"doc%1"_q.arg(media->document()->id)
							: u"other"_q)
						.arg(item->mainView() ? 1 : 0)
						.arg(item->Has<HistoryMessageEdited>() ? 1 : 0)
						.arg(inList(item, Storage::SharedMediaType::Link)
							+ inList(item, Storage::SharedMediaType::Photo) * 2
							+ inList(item, Storage::SharedMediaType::File) * 4)
						.arg(item->originalText().text);
				if (i.value() != now) {
					i.value() = now;
					log(u"state %1 %2"_q.arg(parts[1], now));
				}
			}
		});
		timer->start(5);
	}

	void finishItems(
			const std::vector<Entry> &entries,
			const std::vector<MTPMessage> &messages,
			const QJsonArray &ids,
			uint64 revision,
			bool partial = false) {
		if (!partial && revision != _dialogsRevision) return;
		if (!partial) {
			_dialogsLoaded = true;
		}
		startCaptionTest();
		auto users = QVector<MTPUser>();
		auto dialogs = QVector<MTPDialog>();
		auto list = QVector<MTPMessage>();
		for (const auto &message : messages) {
			list.push_back(message);
		}
		users.push_back(selfUser());
		for (const auto &entry : entries) {
			if (entry.previewFailed) continue;
			const auto userId = peerUserForChat(entry.chatId);
			const auto peerId = peerFromUser(UserId(userId));
			if (entry.summaryText || !entry.lastMessageId) {
				const auto msgId = MsgId(entry.lastMessageId);
				const auto text = entry.summaryText.value_or(QString());
				const auto existing = _chatListSummaries.find(peerId);
				const auto before = (existing != _chatListSummaries.end())
					? existing->second
					: ChatListSummaryData();
				const auto after = text.isEmpty()
					? ChatListSummaryData()
					: ChatListSummaryData{ msgId, text };
				if (before != after) {
					if (after.id) {
						_chatListSummaries.insert_or_assign(peerId, after);
					} else {
						_chatListSummaries.erase(peerId);
					}
					if (const auto item = _session->data().message(peerId, msgId)) {
						item->invalidateChatListEntry();
					}
				}
			}
			if (userId != kSelfUserId) {
				users.push_back(MakeUser(
					userId,
					entry.name,
					false,
					entry.avatar));
			}
			dialogs.push_back(MakeDialog(
				userId,
				entry.lastMessageId,
				entry.fresh,
				entry.firstUnread,
				entry.pinned,
				entry.muted,
				entry.archived,
				entry.outboxRead));
		}
		auto &owner = _session->data();
		owner.processUsers(MTP_vector<MTPUser>(users));
		showSelfAvatar();
		// Never run NewMessageType::Last via applyDialogs except when a confirmed-
		// empty chat receives its first message. Otherwise keep preview items as
		// Existing (so first open always loads a full Core page and open chats
		// never lose loadedAtBottom or get polluted mid-load) and sync the bottom
		// tail for any chat that already has blocks loaded at bottom.
		auto dialogList = QVector<MTPMessage>();
		auto existingPreviews = QVector<MTPMessage>();
		auto chatsToSyncBottom = QSet<int>();
		const auto messagePeerAndId = [](const MTPMessage &message) -> std::pair<PeerId, MsgId> {
			if (message.type() == mtpc_message) {
				const auto &d = message.c_message();
				return { peerFromMTP(d.vpeer_id()), MsgId(d.vid().v) };
			}
			if (message.type() == mtpc_messageService) {
				const auto &d = message.c_messageService();
				return { peerFromMTP(d.vpeer_id()), MsgId(d.vid().v) };
			}
			return { PeerId(), MsgId() };
		};
		for (const auto &message : list) {
			const auto [peerId, msgId] = messagePeerAndId(message);
			if (peerId && msgId) {
				const auto history = owner.historyLoaded(peerId);
				if (history
					&& history->isEmpty()
					&& history->loadedAtTop()
					&& history->loadedAtBottom()) {
					existingPreviews.push_back(message);
					const auto chatId = chatForPeerUser(int(peerToUser(peerId).bare));
					if (chatId > 0) {
						chatsToSyncBottom.insert(chatId);
					}
					continue;
				}
				existingPreviews.push_back(message);
				if (history && history->loadedAtBottom() && !history->isEmpty()) {
					const auto existing = owner.message(peerId, msgId);
					if (!existing || !existing->mainView()) {
						const auto chatId = chatForPeerUser(int(peerToUser(peerId).bare));
						if (chatId > 0) {
							chatsToSyncBottom.insert(chatId);
						}
					}
				}
				continue;
			}
			dialogList.push_back(message);
		}
		if (!existingPreviews.isEmpty()) {
			owner.processMessages(existingPreviews, ::NewMessageType::Existing);
		}
		LOG(("Delta: finishItems entries=%1 dlg=%2 prev=%3 sync=%4")
			.arg(int(entries.size()))
			.arg(int(dialogList.size()))
			.arg(int(existingPreviews.size()))
			.arg(int(chatsToSyncBottom.size())));
		owner.applyDialogs(nullptr, dialogList, dialogs, int(dialogs.size()));
		owner.sendHistoryChangeNotifications();
		for (const auto chatId : chatsToSyncBottom) {
			syncBottom(chatId);
		}
		for (const auto &entry : entries) {
			if (entry.previewFailed) continue;
			const auto history = owner.history(
				peerFromUser(UserId(peerUserForChat(entry.chatId))));
			if (entry.muteKnown) owner.notifySettings().applyBackendMute(history->peer, entry.muted);
			if (entry.bioKnown) {
				history->peer->setAbout(entry.bio);
			}
			if (!entry.draft.isEmpty()) {
				const auto quoted = entry.draft.value(u"quote"_q).toObject()
					.value(u"messageId"_q).toInt();
				auto draft = std::make_unique<Data::Draft>(
					TextWithTags{ entry.draft.value(u"text"_q).toString() },
					FullReplyTo{ .messageId = quoted > 0
						? FullMsgId(history->peer->id, MsgId(quoted)) : FullMsgId() },
					SuggestOptions(), MessageCursor(), Data::WebPageDraft());
				draft->date = TimeId(entry.draft.value(u"timestamp"_q).toInteger());
				history->setCloudDraft(std::move(draft));
			} else if (history->cloudDraft(MsgId(), PeerId())) {
				history->clearCloudDraft({}, {});
			}
			if (entry.archived) {
				const auto archive = owner.folder(Data::Folder::kId);
				archive->chatsList()->setLoaded();
				if (history->folder() != archive) {
					history->setFolder(archive);
				}
			} else if (history->folder()) {
				history->clearFolder();
			}
			history->updateChatListSortPosition();
			if (!history->inChatList()) {
				owner.refreshChatListEntry(history);
			}
		}
		if (partial) {
			for (const auto &id : ids) {
				_knownListedChats.insert(id.toInt());
			}
		} else {
			auto listed = QSet<int>();
			for (const auto &id : ids) listed.insert(id.toInt());
			for (const auto chat : _knownListedChats) {
				if (listed.contains(chat)) continue;
				const auto peerId = peerFromUser(UserId(peerUserForChat(chat)));
				_chatListSummaries.erase(peerId);
				if (const auto history = owner.historyLoaded(peerId)) {
					owner.removeChatListEntry(history);
					history->clearFolder();
				}
			}
			_knownListedChats = listed;
		}
		owner.chatsList()->setLoaded();
		if (const auto archive = owner.folderLoaded(Data::Folder::kId)) {
			archive->chatsList()->setLoaded();
			archive->updateChatListExistence();
		}
		onPerfFinishItems(int(entries.size()), !partial);
	}

public:
	[[nodiscard]] std::shared_ptr<DeltaRpc> rpc() const {
		return _rpc;
	}
	[[nodiscard]] int chatIdForPeer(int userId) const {
		return chatForPeerUser(userId);
	}
	[[nodiscard]] UserData *userForChat(int chatId) const {
		if (chatId <= 0) {
			return nullptr;
		}
		return _session->data().user(UserId(peerUserForChat(chatId)));
	}

	const not_null<Main::Session*> _session;
	const std::shared_ptr<DeltaRpc> _rpc;
	std::unique_ptr<ChatSendPermissions> _permissions;
	int _permissionFocus = 0;
	std::shared_ptr<DraftStore> _drafts;
	std::unique_ptr<ReplyStore> _replies;
	std::shared_ptr<ComposeQueueStore> _queues;
	std::unique_ptr<ComposeQueueSender> _queueSender;
	std::set<std::pair<int, int>> _queueRuns;
	std::map<std::pair<int, int>, PendingComposeBatch> _batches;
	std::map<std::pair<int, int>, std::weak_ptr<PreparedSend>> _preparations;
	std::unique_ptr<BackupTransfers> _backups;
	std::unique_ptr<ProfileActivity> _profileActivity;
	int _accountId = 0;
	QString _selfName;
	QString _selfAvatar;
	int _selfAvatarRevision = 0;
	int _dialogsEpoch = 0;
	uint64 _dialogsRevision = 0;
	QSet<int> _knownListedChats;
	struct ChatListSummaryData {
		MsgId id;
		QString text;

		friend bool operator==(const ChatListSummaryData &, const ChatListSummaryData &) = default;
	};
	std::map<PeerId, ChatListSummaryData> _chatListSummaries;
	AccountScope _accountScope;
	QSet<int> _deletedMessages;
	MessageChanges _messageChanges;
	QSet<int> _pendingMuteChats;
	QSet<int> _pendingContactBlocks;
	std::set<std::pair<int, int>> _pendingContactRequests;
	bool _switching = false;
	const std::shared_ptr<bool> _aliveOwner = std::make_shared<bool>(true);
	const std::weak_ptr<bool> _alive = _aliveOwner;
	QHash<int, QString> _names;
	QHash<int, QString> _avatars;
	int _selfChat = 0;
	QTimer _reload;
	QTimer _partialReload;
	QTimer _chatlistDiffTimer;
	QTimer _draftDebounce;
	struct PendingDraft {
		int accountId = 0;
		int chatId = 0;
		QString text;
		int quotedMessageId = 0;
	};
	std::optional<PendingDraft> _pendingDraft;
	QSet<int> _dirtyChats;
	QSet<int> _metadataFetched;
	QSet<int> _archivedChats;
	QHash<int, int> _chatContacts;
	QHash<int, QString> _chatKinds;
	bool _dialogsLoaded = false;
	bool _fullLoadInFlight = false;
	bool _pumping = false;
	rpl::variable<int> _connectivity = 0;
	QJsonArray _cachedProfiles;

};

// Core events may arrive before the send reply. Keep the authoritative item,
// or remove the pending item if Core has already confirmed its deletion.
bool ApplySendResult(
		not_null<Bridge*> bridge,
		not_null<Main::Session*> session,
		FullMsgId pendingId,
		int id,
		const QString &error) {
	const auto notify = gsl::finally([&] {
		session->data().sendHistoryChangeNotifications();
	});
	const auto local = session->data().message(pendingId);
	if (!error.isEmpty() || id <= 0) {
		if (local) local->sendFailed();
		bridge->reportError(error.isEmpty() ? u"Message was not sent."_q : error);
		return false;
	}
	if (local && local->isSending()) {
		const auto existing = session->data().message(pendingId.peer, MsgId(id));
		if (bridge->_deletedMessages.contains(id) || existing) {
			const auto history = local->history();
			local->destroy();
			history->requestChatListMessage();
		} else {
			local->setRealId(MsgId(id));
		}
	}
	return true;
}

qint64 MessageMediaId(int messageId) {
	return MediaIdentity(GlobalBridge ? GlobalBridge->_accountId : 0, messageId);
}

} // namespace

bool Active() {
	return GlobalBridge != nullptr;
}

int ActiveAccountId() {
	return GlobalBridge ? GlobalBridge->_accountId : 0;
}

int ChatIdForUser(uint64 userId) {
	if (!GlobalBridge || !CoreIdFitsInt(userId)) {
		return 0;
	}
	return GlobalBridge->chatIdForPeer(int(userId));
}

UserData *UserForChatId(int chatId) {
	return GlobalBridge ? GlobalBridge->userForChat(chatId) : nullptr;
}

UserData *UserForCallChat(
		int accountId,
		int chatId,
		const QString &name,
		const QString &avatarPath) {
	if (!GlobalBridge || chatId <= 0) {
		return nullptr;
	}
	if (accountId <= 0 || accountId == GlobalBridge->_accountId) {
		const auto user = GlobalBridge->userForChat(chatId);
		if (user && !name.isEmpty() && user->name().isEmpty()) {
			user->setName(name, QString(), QString(), QString());
		}
		return user;
	}
	constexpr auto kCrossAccountCallUserBase = uint64(900'000'000ULL);
	const auto syntheticId = kCrossAccountCallUserBase
		+ uint64(accountId) * 100'000ULL
		+ uint64(chatId);
	if (!name.isEmpty() || !avatarPath.isEmpty()) {
		GlobalBridge->_session->data().processUsers(MTP_vector<MTPUser>(
			QVector<MTPUser>{ MakeUser(
				syntheticId,
				name.isEmpty() ? u"Incoming call"_q : name,
				false,
				avatarPath) }));
	}
	return GlobalBridge->_session->data().user(UserId(syntheticId));
}

void ListBlockedContacts(Fn<void(std::vector<BlockedContact>, QString)> done) {
	if (GlobalBridge) GlobalBridge->listBlockedContacts(std::move(done));
	else done({}, u"No profile selected."_q);
}

void SetContactBlocked(int contactId, bool blocked, Fn<void(QString)> done) {
	if (GlobalBridge) GlobalBridge->setContactBlocked(contactId, blocked, std::move(done));
	else done(u"No profile selected."_q);
}

void SetChatMute(int userId, int durationSeconds) {
	if (GlobalBridge) GlobalBridge->setChatMute(userId, durationSeconds);
}

std::shared_ptr<PreparedSend> BeginPreparedSend(int userId) {
	return GlobalBridge ? GlobalBridge->beginPreparedSend(userId) : nullptr;
}

std::shared_ptr<ComposeBatch> BeginPreparedBatch(int userId,
		std::vector<ComposeDraft> selection, Fn<void(bool)> done, std::vector<ForwardSource> forwards) {
	return GlobalBridge ? GlobalBridge->beginPreparedBatch(userId, std::move(selection), std::move(done), std::move(forwards)) : nullptr;
}

std::optional<std::vector<ForwardSource>> CollectForwardSources(
		const std::vector<not_null<HistoryItem*>> &items) {
	return GlobalBridge ? GlobalBridge->collectForwardSources(items) : std::nullopt;
}

std::shared_ptr<ComposeBatch> PendingPreparedBatch(int userId) {
	return GlobalBridge ? GlobalBridge->pendingPreparedBatch(userId) : nullptr;
}

void CheckNewAttachmentBatch(int userId, Fn<void(QString)> done) {
	if (GlobalBridge) GlobalBridge->checkNewAttachmentBatch(userId, std::move(done));
}

int AccountGeneration() {
	return GlobalBridge ? GlobalBridge->_dialogsEpoch : -1;
}

std::function<bool()> CaptureAccountGuard() {
	return GlobalBridge ? GlobalBridge->_accountScope.guard() : std::function<bool()>();
}

rpl::producer<int> AccountViewResets() {
	return AccountViewRevision.changes();
}

void SendNotificationReply(uint64 userId, QString text) {
	if (GlobalBridge) GlobalBridge->sendNotificationReply(userId, std::move(text));
}

void LoadSavedReplies(Fn<void(std::vector<SavedReply>, QString)> done) {
	if (GlobalBridge) GlobalBridge->loadSavedReplies(std::move(done));
}

void SendSavedReply(SavedReply reviewed, Fn<void(QString)> done) {
	if (GlobalBridge) GlobalBridge->changeSavedReply(std::move(reviewed), false, std::move(done));
}

void DiscardSavedReply(SavedReply reviewed, Fn<void(QString)> done) {
	if (GlobalBridge) GlobalBridge->changeSavedReply(std::move(reviewed), true, std::move(done));
}

rpl::producer<int> ComposerChanges() {
	return ComposerRevision.changes();
}

bool ComposerWritable(int userId) {
	return GlobalBridge && GlobalBridge->composerWritable(userId);
}

std::optional<bool> ComposerSendKnown(int userId) {
	return GlobalBridge
		? GlobalBridge->composerSendKnown(userId)
		: std::nullopt;
}

bool ComposerSendAllowed(int userId) {
	return GlobalBridge && GlobalBridge->composerSendAllowed(userId);
}

std::optional<bool> ComposerContactRequest(int userId) {
	return GlobalBridge
		? GlobalBridge->composerContactRequest(userId)
		: std::nullopt;
}

bool ComposerDeclineIsBlock(int userId) {
	return GlobalBridge && GlobalBridge->composerDeclineIsBlock(userId);
}

bool ComposerCanDeclineContactRequest(int userId) {
	return GlobalBridge && GlobalBridge->composerCanDeclineContactRequest(userId);
}

bool ComposerDeclineNeedsDeletionConfirm(int userId) {
	return GlobalBridge && GlobalBridge->composerDeclineNeedsDeletionConfirm(userId);
}

bool ContactRequestBusy(int userId) {
	return GlobalBridge && GlobalBridge->contactRequestBusy(userId);
}

void AcceptContactRequest(int userId, Fn<void(QString)> done) {
	if (GlobalBridge) {
		GlobalBridge->acceptContactRequest(userId, std::move(done));
	} else if (done) {
		done(kContactRequestUnavailable);
	}
}

void DeclineContactRequest(int userId, bool confirmed, Fn<void(QString)> done) {
	if (GlobalBridge) {
		GlobalBridge->declineContactRequest(userId, confirmed, std::move(done));
	} else if (done) {
		done(kContactRequestUnavailable);
	}
}

QString ComposerSendUnavailable(int userId) {
	return GlobalBridge
		? GlobalBridge->outgoingDenied(userId)
		: kCoreSendUnknown;
}

void WatchComposerChat(int userId) {
	if (GlobalBridge) GlobalBridge->watchComposerChat(userId);
}

void ObserveComposerChat(int userId) {
	if (GlobalBridge) GlobalBridge->observeComposerChat(userId);
}

bool BackupExportInProgress() {
	return AnyBackupExportInProgress();
}

bool PreparingSendPreventsQuit() {
	return GlobalBridge && GlobalBridge->preparingSendPreventsQuit();
}

void SendComposerText(int userId, const QString &text, int quote, Fn<void(bool)> done) {
	if (GlobalBridge) GlobalBridge->sendComposerDraft(userId, ComposeDraft{ text, quote }, std::move(done));
}

void SendComposerAttachment(int userId, ComposeDraft draft, Fn<void(bool)> done) {
	if (GlobalBridge) GlobalBridge->sendComposerDraft(userId, std::move(draft), std::move(done));
}

void DiscardDraftAttachment(int userId, const QString &file, Fn<void(bool)> done) {
	if (GlobalBridge) GlobalBridge->discardDraftAttachment(userId, file, std::move(done));
}

QString DraftAttachmentName(int userId) {
	return GlobalBridge ? GlobalBridge->draftAttachmentName(userId) : QString();
}

void SaveDraft(int userId, const QString &text, int quotedMessageId) {
	if (GlobalBridge) GlobalBridge->saveDraft(userId, text, quotedMessageId);
}

void LoadDraft(int userId, Fn<void(ComposeDraft)> done) {
	if (GlobalBridge) GlobalBridge->loadDraft(userId, std::move(done));
}

void LoadComposeQueue(int userId, Fn<void(ComposeQueue, QString)> done) {
	if (GlobalBridge) GlobalBridge->loadComposeQueue(userId, std::move(done));
}

void SendComposeQueue(int userId, ComposeQueue reviewed, Fn<void(bool)> done) {
	if (GlobalBridge) GlobalBridge->sendComposeQueue(userId, std::move(reviewed), std::move(done));
}

void DiscardComposeQueueEntry(int userId, ComposeQueue reviewed, Fn<void(bool)> done) {
	if (GlobalBridge) GlobalBridge->discardComposeQueueEntry(userId, std::move(reviewed), std::move(done));
}

void RequestMessageData(int userId, int messageId, Fn<void()> done) {
	if (GlobalBridge) GlobalBridge->requestMessageData(userId, messageId, std::move(done));
	else if (done) done();
}

bool IsGroup(uint64 userId) {
	return GroupChats.contains(userId);
}

bool IsDirectChat(uint64 userId) {
	return userId == kSelfUserId || DirectChats.contains(userId);
}

std::optional<ContactRow> ContactForPeer(uint64 userId) {
	const auto i = SenderContacts.constFind(userId);
	return i == SenderContacts.cend() ? std::nullopt : std::make_optional(*i);
}

std::optional<bool> MessageUnread(int messageId) {
	const auto i = CoreMessages.constFind(messageId);
	if (i == CoreMessages.cend() || i->value(u"fromId"_q).toInt() <= 1) {
		return std::nullopt;
	}
	const auto state = i->value(u"state"_q).toInt();
	return state == 10 || state == 13;
}

void DeleteMessages(const QVector<int> &ids, bool revoke, Fn<void()> done) {
	const auto bridge = GlobalBridge;
	if (!bridge) return;
	auto messages = QJsonArray();
	for (const auto id : ids) messages.append(id);
	DeleteCoreMessages(bridge->_rpc, bridge->_accountScope,
		bridge->_accountId, messages, revoke, [=](QString error) {
			if (!error.isEmpty()) {
				bridge->reportError(error);
			} else {
				for (const auto id : ids) bridge->markDeleted(id);
				bridge->_reload.start();
				if (done) done();
			}
		});
}

void DeleteHistory(
		bool self,
		int userId,
		bool justClear,
		bool revoke,
		Fn<void(HistoryDeletionResult)> done,
		std::optional<HistoryDateRange> dates) {
	const auto bridge = GlobalBridge;
	if (!bridge) return;
	bridge->deleteHistory(self, userId, justClear, revoke, std::move(done), dates);
}

std::optional<int> ChannelViewCount(int messageId) {
	const auto found = ChannelViews.constFind(messageId);
	return found == ChannelViews.cend() ? std::nullopt : std::optional<int>(found.value());
}

void MessageInfo(int messageId, Fn<void(QString, QString)> done) {
	if (!GlobalBridge) {
		done({}, u"No active account."_q);
		return;
	}
	const auto bridge = GlobalBridge;
	const auto guard = bridge->_alive;
	const auto epoch = bridge->_dialogsEpoch;
	bridge->call(u"get_message_info"_q, { bridge->_accountId, messageId },
		[=](QJsonObject reply) {
			if (guard.expired() || epoch != bridge->_dialogsEpoch) return;
			done(reply.value(u"result"_q).toString(), HasError(reply) ? ErrorText(reply) : QString());
		});
}

QJsonObject SharedContactData(int messageId) {
	return SharedContacts.value(messageId);
}

void DeleteContact(int contactId, bool deleteChat, Fn<void(QString)> done) {
	if (!GlobalBridge || contactId <= 9) {
		done(u"No contact selected."_q);
		return;
	}
	const auto bridge = GlobalBridge;
	const auto guard = bridge->_alive;
	const auto epoch = bridge->_dialogsEpoch;
	const auto valid = [=] { return !guard.expired() && epoch == bridge->_dialogsEpoch; };
	const auto remove = [=] {
		if (!valid()) return;
		bridge->call(u"delete_contact"_q, { bridge->_accountId, contactId }, [=](QJsonObject reply) {
			if (!valid()) return;
			bridge->_reload.start();
			done(HasError(reply) ? ErrorText(reply) : QString());
		});
	};
	if (!deleteChat) {
		remove();
		return;
	}
	bridge->call(u"get_chat_id_by_contact_id"_q, { bridge->_accountId, contactId }, [=](QJsonObject reply) {
		if (!valid()) return;
		if (HasError(reply)) { done(ErrorText(reply)); return; }
		const auto chatId = reply.value(u"result"_q).toInt();
		if (!chatId) { remove(); return; }
		bridge->call(u"delete_chat"_q, { bridge->_accountId, chatId }, [=](QJsonObject reply) {
			if (!valid()) return;
			if (HasError(reply)) { done(ErrorText(reply)); return; }
			if (const auto peer = bridge->_session->data().userLoaded(UserId(chatId))) {
				bridge->_session->data().deleteConversationLocally(peer);
			}
			bridge->_reload.start();
			remove();
		});
	});
}

void DeleteChatAndContact(uint64 userId) {
	if (!GlobalBridge || !userId) {
		return;
	}
	const auto chatId = ChatIdForUser(userId);
	if (chatId <= 0) {
		return;
	}
	const auto bridge = GlobalBridge;
	const auto guard = bridge->_alive;
	const auto epoch = bridge->_dialogsEpoch;
	const auto valid = [=] { return !guard.expired() && epoch == bridge->_dialogsEpoch; };
	bridge->call(u"get_chat_contacts"_q, { bridge->_accountId, chatId }, [=](QJsonObject contactsReply) {
		if (!valid()) return;
		auto contactId = 0;
		for (const auto &v : contactsReply.value(u"result"_q).toArray()) {
			const auto cid = v.toInt();
			if (cid > 9) {
				contactId = cid;
				break;
			}
		}
		bridge->call(u"delete_chat"_q, { bridge->_accountId, chatId }, [=](QJsonObject reply) {
			if (!valid()) return;
			if (!HasError(reply)) {
				if (const auto peer = bridge->_session->data().userLoaded(UserId(userId))) {
					bridge->_session->data().deleteConversationLocally(peer);
				}
			}
			bridge->_reload.start();
			if (contactId > 9 && !HasError(reply)) {
				bridge->call(u"delete_contact"_q, { bridge->_accountId, contactId }, [=](QJsonObject) {
					if (!valid()) return;
					bridge->_reload.start();
				});
			}
		});
	});
}

bool IsChannel(uint64 userId) {
	const auto type = ChannelInfos.value(userId).value(u"chatType"_q).toString();
	return Active() && (type == u"OutBroadcast"_q || type == u"InBroadcast"_q);
}

bool IsReadOnlyChannel(uint64 userId) {
	return IsChannel(userId) && ChannelInfos.value(userId).value(u"chatType"_q).toString() == u"InBroadcast"_q;
}

rpl::producer<bool> ChannelWriteAccess(uint64 userId) {
	return ChannelRevision.value() | rpl::map([=](int) { return !IsReadOnlyChannel(userId); });
}

rpl::producer<QString> ChannelStatusValue(uint64 userId) {
	return ChannelRevision.value() | rpl::map([=](int) { return StatusSubtitle(userId).value_or(u"channel"_q); });
}

void ChannelRequest(int userId, const QString &method, const QJsonArray &args,
		Fn<void(QJsonValue, QString)> done) {
	if (!GlobalBridge) { done({}, u"Delta Chat is not running."_q); return; }
	GlobalBridge->channelRequest(userId, method, args, std::move(done));
}

std::optional<QString> StatusSubtitle(uint64 userId) {
	if (!GlobalBridge) {
		return std::nullopt;
	}
	if (IsSystemUser(userId)) {
		return QString();
	}
	if (IsChannel(userId)) {
		if (IsReadOnlyChannel(userId)) return u"channel"_q;
		const auto info = ChannelInfos.value(userId);
		if (!info.contains(u"contactIds"_q)) return u"channel"_q;
		const auto ids = info.value(u"contactIds"_q).toArray();
		const auto count = std::count_if(ids.begin(), ids.end(), [](const QJsonValue &id) { return id.toInt() > 9; });
		return count == 1 ? u"1 subscriber"_q : u"%1 subscribers"_q.arg(count);
	}
	if (GroupChats.contains(userId)) {
		const auto it = GroupMemberCounts.constFind(userId);
		if (it != GroupMemberCounts.cend() && *it > 0) {
			return *it == 1 ? u"1 member"_q : u"%1 members"_q.arg(*it);
		}
		return u"group"_q;
	}
	const auto known = PeerSubtitles.constFind(userId);
	if (known != PeerSubtitles.cend() && known->lastSeen > 0) {
		return std::nullopt;
	}
	if (known != PeerSubtitles.cend()) {
		return known->line;
	}
	return QString();
}

std::shared_ptr<DeltaRpc> SharedRpc() {
	return GlobalBridge ? GlobalBridge->rpc() : nullptr;
}

QString SelfAddress() {
	return GlobalSelfAddress;
}

bool IsSystemUser(uint64 userId) {
	return GlobalSystemUsers.contains(userId);
}

rpl::producer<int> Connectivity(not_null<Main::Session*> session) {
	if (!OwnsSession(session)) {
		return rpl::single(0);
	}
	const auto weak = base::make_weak(session);
	return GlobalBridge->connectivity() | rpl::map([=](int value) {
		return (weak && OwnsSession(weak.get())) ? value : 0;
	});
}

QByteArray AvatarContent(quint64 photoId) {
	constexpr auto kLimit = 64 * 1024 * 1024; // As in Images::Read.
	const auto path = AvatarFiles.value(qint64(photoId));
	if (path.isEmpty()) {
		return {};
	}
	auto file = QFile(path);
	return (file.size() <= kLimit && file.open(QIODevice::ReadOnly))
		? file.readAll()
		: QByteArray();
}

QImage AvatarImage(QByteArray content) {
	return content.isEmpty()
		? QImage()
		: Images::Read({
			.content = std::move(content),
			.maxSize = QSize(256, 256),
		}).image;
}

QImage AvatarImage(quint64 photoId) {
	return AvatarImage(AvatarContent(photoId));
}

std::optional<DeliveryState> MessageDelivery(int messageId) {
	const auto summaryIt = CoreSummaryStatuses.constFind(messageId);
	const auto summary = (summaryIt != CoreSummaryStatuses.cend())
		? *summaryIt
		: 0;
	const auto i = CoreMessages.constFind(messageId);
	if (i != CoreMessages.cend()) {
		if (i->contains(u"fromId"_q) && i->value(u"fromId"_q).toInt() != 1) {
			return std::nullopt;
		}
		const auto state = i->value(u"state"_q).toInt();
		return (state == 28
			|| summary == 28
			|| (state == 26 && CoreReadReceipts.value(messageId) > 0))
			? DeliveryState::Read
			: state == 26 ? DeliveryState::Sent
			: state == 24 ? DeliveryState::Failed
			: DeliveryState::Pending;
	}
	if (summary >= 20 && summary <= 28) {
		return (summary == 28
			|| (summary == 26 && CoreReadReceipts.value(messageId) > 0))
			? DeliveryState::Read
			: summary == 26 ? DeliveryState::Sent
			: summary == 24 ? DeliveryState::Failed
			: DeliveryState::Pending;
	}
	return std::nullopt;
}

bool CanEditMessage(int messageId) {
	return Active() && CanEditCoreMessage(CoreMessages.value(messageId));
}

bool CanDownloadMessage(int messageId) {
	return Active() && CanDownloadMessageState(CoreMessages.value(messageId)
		.value(u"downloadState"_q).toString());
}

bool OwnsSession(not_null<Main::Session*> session) {
	return GlobalBridge && GlobalBridge->_session.get() == session.get();
}

QString ChatListSummary(not_null<const HistoryItem*> item) {
	if (!OwnsSession(&item->history()->session())) {
		return {};
	}
	const auto &summaries = GlobalBridge->_chatListSummaries;
	const auto summary = summaries.find(item->history()->peer->id);
	return (summary != summaries.end() && summary->second.id == item->id)
		? summary->second.text
		: QString();
}

PhotoData *EnsurePeerAvatarPhoto(not_null<PeerData*> peer) {
	if (!OwnsSession(&peer->session())) {
		return nullptr;
	}
	const auto id = peer->userpicPhotoId();
	if (!id) {
		return nullptr;
	}
	const auto existing = peer->owner().photo(id);
	if (existing && existing->date()) {
		return existing;
	}
	const auto path = AvatarFiles.value(qint64(id));
	if (path.isEmpty() || !QFileInfo::exists(path)) {
		return nullptr;
	}
	const auto image = ::Images::Read({ .path = path }).image;
	if (image.isNull()) {
		return nullptr;
	}
	const auto info = QFileInfo(path);
	const auto date = std::max(
		1,
		int(info.lastModified().toSecsSinceEpoch()));
	PhotoFiles.insert(qint64(id), path);
	auto pngBytes = QByteArray();
	{
		auto buffer = QBuffer(&pngBytes);
		if (buffer.open(QIODevice::WriteOnly)) {
			image.save(&buffer, "PNG");
		}
	}
	const auto size = pngBytes.isEmpty()
		? MTP_photoSize(
			MTP_string("y"),
			MTP_int(image.width()),
			MTP_int(image.height()),
			MTP_int(int(info.size())))
		: MTP_photoCachedSize(
			MTP_string("y"),
			MTP_int(image.width()),
			MTP_int(image.height()),
			MTP_bytes(pngBytes));
	const auto mtpPhoto = MTP_photo(
		MTP_flags(0),
		MTP_long(qint64(id)),
		MTP_long(1),
		MTP_bytes(QByteArray()),
		MTP_int(date),
		MTP_vector<MTPPhotoSize>(1, size),
		MTPVector<MTPVideoSize>(),
		MTP_int(2));
	const auto photo = peer->owner().processPhoto(mtpPhoto);
	if (!pngBytes.isEmpty()) {
		KeepReadyPhoto(id, image, pngBytes);
	}
	return photo;
}

bool HasWebxdc(not_null<HistoryItem*> item) {
	if (!OwnsSession(&item->history()->session())) {
		return false;
	}
	const auto id = item->id.bare;
	if (id <= 9 || id > std::numeric_limits<int>::max()) {
		return false;
	}
	const auto data = CoreMessages.value(int(id));
	if (data.value(u"viewType"_q).toString() == u"Webxdc"_q) {
		return true;
	}
	return WebxdcInfoParent(data) > 0;
}

bool HasWebxdcInfoLink(not_null<HistoryItem*> item) {
	return OwnsSession(&item->history()->session())
		&& IsServerMsgId(item->id)
		&& WebxdcInfoParent(CoreMessages.value(item->id.bare)) > 0;
}

QImage WebxdcNotificationIcon(not_null<HistoryItem*> item) {
	if (!GlobalBridge || !HasWebxdcInfoLink(item)) {
		return {};
	}
	const auto parentId = WebxdcInfoParent(CoreMessages.value(item->id.bare));
	const auto path = WebxdcIcons.value(parentId);
	if (!path.isEmpty()) {
		return ::Images::Read({ .path = path, .maxSize = QSize(96, 96) }).image;
	}
	GlobalBridge->fetchWebxdcInfo(parentId);
	if (WebxdcFetching.contains(parentId) || WebxdcIconFetching.contains(parentId)) {
		WebxdcIconWaiters[parentId].insert(item->fullId());
	}
	return {};
}

void OpenWebxdcItem(
		not_null<Window::SessionController*> controller,
		not_null<HistoryItem*> item) {
	if (!GlobalBridge
		|| &controller->session() != &item->history()->session()
		|| !HasWebxdc(item)) {
		return;
	}
	const auto id = int(item->id.bare);
	const auto data = CoreMessages.value(id);
	const auto accountId = GlobalBridge->_accountId;
	const auto chatId = data.value(u"chatId"_q).toInt();
	if (data.value(u"viewType"_q).toString() == u"Webxdc"_q) {
		OpenWebxdc(controller, accountId, chatId, id);
		return;
	}
	const auto parentId = WebxdcInfoParent(data);
	if (parentId <= 0) {
		return;
	}
	const auto weakCtrl = base::make_weak(controller.get());
	const auto request = RequestWebxdcOpen(accountId, chatId, parentId);
	GlobalBridge->call(
		u"get_webxdc_href"_q,
		{ accountId, id },
		[weakCtrl, accountId, chatId, parentId, request](QJsonObject reply) {
			if (const auto ctrl = weakCtrl.get()) {
				const auto href = HasError(reply)
					? QString()
					: reply.value(u"result"_q).toString();
				OpenWebxdc(
					ctrl,
					accountId,
					chatId,
					parentId,
					href,
					request);
			}
		});
}

bool HasFullMessage(not_null<HistoryItem*> item) {
	if (!OwnsSession(&item->history()->session())) {
		return false;
	}
	const auto id = item->id.bare;
	if (id <= 9 || id > std::numeric_limits<int>::max()) {
		return false;
	}
	return FullMessageFlag(CoreMessages.value(int(id)), int(id));
}

void LoadFullMessage(
		not_null<Main::Session*> session,
		int messageId,
		const AccountScope &scope,
		Fn<void(FullMessageResult)> done) {
	if (!OwnsSession(session)) {
		done({
			FullMessageOutcome::Unavailable,
			{},
			{},
			kFullMessageUnavailable,
		});
		return;
	}
	if (!FullMessageFlag(CoreMessages.value(messageId), messageId)) {
		done({
			FullMessageOutcome::Unavailable,
			{},
			{},
			kFullMessageUnavailable,
		});
		return;
	}
	const auto bridge = GlobalBridge;
	const auto account = bridge->_accountId;
	const auto epoch = bridge->_dialogsEpoch;
	const auto alive = bridge->_alive;
	const auto current = bridge->_accountScope.guard();
	const auto expectedChat = FullMessageChatFromMetadata(
		CoreMessages.value(messageId)).value_or(0);
	auto request = [=](
			QString method,
			QJsonArray args,
			DeltaRpc::Callback cb) {
		if (!GlobalBridge || alive.expired() || !OwnsSession(session)) {
			return;
		}
		if (epoch != GlobalBridge->_dialogsEpoch
			|| GlobalBridge->_accountId != account
			|| (current && !current())) {
			return;
		}
		const auto rpc = GlobalBridge->_rpc;
		if (!rpc) {
			return;
		}
		rpc->call(method, args, [=](QJsonObject reply) {
			if (!GlobalBridge || alive.expired() || !OwnsSession(session)) {
				return;
			}
			if (epoch != GlobalBridge->_dialogsEpoch
				|| GlobalBridge->_accountId != account
				|| (current && !current())) {
				return;
			}
			cb(std::move(reply));
		});
	};
	ReadFullMessage(
		std::move(request),
		scope,
		account,
		messageId,
		expectedChat,
		std::move(done));
}

void DownloadMessage(int messageId) {
	if (GlobalBridge) GlobalBridge->downloadMessage(messageId);
}

void ApplyMessageData(not_null<HistoryItem*> item) {
	if (!OwnsSession(&item->history()->session())) {
		return;
	}
	const auto data = CoreMessages.value(item->id.bare);
	if (IsWebxdcInfo(data)) {
		const auto wasService = item->isService();
		const auto text = data.value(u"text"_q).toString();
		if (!wasService || item->originalText().text != text) {
			item->updateServiceText({ TextWithEntities{ text } });
		}
		if (!wasService) {
			item->history()->owner().requestItemViewRefresh(item);
		}
		return;
	}
	item->setAnonymousForwarded(data.value(u"isForwarded"_q).toBool());
	const auto fromId = data.value(u"fromId"_q).toInt();
	if (fromId > 1 && !data.value(u"isInfo"_q).toBool()) {
		const auto sender = data.value(u"sender"_q).toObject();
		const auto peerId = kContactUserIdBase + uint64(fromId);
		auto contact = ContactRow();
		contact.id = fromId;
		contact.name = sender.value(u"displayName"_q).toString();
		contact.address = sender.value(u"address"_q).toString();
		contact.avatar = sender.value(u"profileImage"_q).toString();
		if (contact.name.isEmpty()) contact.name = contact.address;
		if (contact.name.isEmpty()) contact.name = u"Unknown sender"_q;
		SenderContacts.insert(peerId, contact);
		const auto user = item->history()->owner().user(UserId(peerId));
		user->setName(contact.name, QString(), QString(), QString());
		const auto photo = MakeProfilePhoto(contact.avatar);
		const auto photoId = (photo.type() == mtpc_userProfilePhoto)
			? PhotoId(photo.c_userProfilePhoto().vphoto_id().v)
			: PhotoId(0);
		if (photoId ? (user->userpicPhotoId() != photoId) : user->hasUserpic()) {
			user->setPhoto(photo);
		}
		item->setBackendSender(user);
	}
	const auto quote = data.value(u"quote"_q).toObject();
	item->setBackendAuthorPresentation(
		CoreOverrideSenderName(data),
		CoreHasOriginalMsgId(data),
		data.value(u"isInfo"_q).toBool(),
		quote.value(u"authorDisplayName"_q).toString(),
		CoreOverrideSenderName(quote));
	const auto path = data.value(u"file"_q).toString();
	const auto mime = data.value(u"fileMime"_q).toString();
	const auto kind = data.value(u"viewType"_q).toString();
	if (kind == u"Webxdc"_q && GlobalBridge) {
		GlobalBridge->fetchWebxdcInfo(int(item->id.bare));
	}
	if (const auto media = item->media()) {
		if (const auto document = media->document();
			document && document->isVoiceMessage()
			&& !path.isEmpty() && QFileInfo::exists(path)) {
			document->setBackendFileLocation(Core::FileLocation(path));
		}
	}
	const auto name = data.value(u"fileName"_q).toString();
	const auto gif = LooksLikeGif(kind, mime, path, name);
	const auto sticker = !gif && LooksLikeSticker(kind, mime, path, name);
	const auto video = !gif && !sticker && LooksLikeVideo(kind, mime, path);
	const auto file = kind == u"File"_q
		&& !gif
		&& !sticker
		&& !LooksLikeImage(kind, mime, path, name)
		&& !LooksLikeVoice(kind, mime, path);
	if ((gif || sticker || video || file)
		&& !path.isEmpty() && QFileInfo::exists(path)) {
		const auto id = DocumentId(MessageMediaId(int(item->id.bare)));
		const auto document = item->history()->owner().document(id);
		if (document->filepath(true) != path) {
			const auto fileName = name.isEmpty() ? QFileInfo(path).fileName() : name;
			if (sticker) {
				const auto isTgs = LooksLikeTgs(mime, path, fileName);
				const auto isWebm = !isTgs && LooksLikeWebmSticker(mime, path, fileName);
				auto dims = QSize(
					data.value(u"dimensionsWidth"_q).toInt(),
					data.value(u"dimensionsHeight"_q).toInt());
				if (dims.isEmpty() && !isTgs && !isWebm) {
					dims = QImageReader(path).size();
				}
				if (dims.isEmpty()) {
					dims = QSize(512, 512);
				}
				document->setLocalFile(
					fileName,
					isTgs
						? u"application/x-tgsticker"_q
						: (isWebm
							? u"video/webm"_q
							: (mime.isEmpty() ? u"image/webp"_q : mime)));
				document->setattributes(QVector<MTPDocumentAttribute>{
					MTP_documentAttributeImageSize(
						MTP_int(dims.width()),
						MTP_int(dims.height())),
					MTP_documentAttributeSticker(
						MTP_flags(0),
						MTP_string(QString()),
						MTP_inputStickerSetEmpty(),
						MTPMaskCoords()),
					MTP_documentAttributeFilename(MTP_string(fileName)),
				});
				if (const auto info = document->sticker()) {
					if (isTgs) {
						info->type = StickerType::Tgs;
					} else if (isWebm) {
						info->type = StickerType::Webm;
					}
				}
			} else if (gif) {
				auto dims = QSize(
					data.value(u"dimensionsWidth"_q).toInt(),
					data.value(u"dimensionsHeight"_q).toInt());
				if (dims.isEmpty()) {
					dims = QImageReader(path).size();
				}
				document->setLocalFile(
					fileName,
					mime.isEmpty() ? u"image/gif"_q : mime);
				document->type = AnimatedDocument;
				document->dimensions = dims.isEmpty() ? QSize(320, 240) : dims;
			} else if (video) {
				document->setLocalVideo(name,
					mime.isEmpty() ? u"video/mp4"_q : mime,
					QSize(data.value(u"dimensionsWidth"_q).toInt(),
						data.value(u"dimensionsHeight"_q).toInt()),
					data.value(u"duration"_q).toInt());
			} else {
				document->setLocalFile(fileName,
					mime.isEmpty() ? u"application/octet-stream"_q : mime);
			}
			document->size = QFileInfo(path).size();
			document->setBackendFileLocation(Core::FileLocation(path));
		}
		item->setLocalDocument(
			document,
			sticker ? QString() : data.value(u"text"_q).toString());
	}
	item->history()->owner().notifyItemDataChange(item);
	item->history()->updateChatListEntry();
	item->history()->owner().requestItemViewRefresh(item);
}

QString MessageAuthorOverride(not_null<HistoryItem*> item) {
	if (!OwnsSession(&item->history()->session())) {
		return {};
	}
	return item->backendAuthorOverride();
}

bool MessageShowsCoreAuthor(not_null<HistoryItem*> item) {
	if (!OwnsSession(&item->history()->session())) {
		return false;
	}
	auto visibility = CoreAuthorVisibility();
	const auto type = CoreChatTypes.constFind(
		item->history()->peer->id.value);
	if (type != CoreChatTypes.cend()) {
		visibility.chatType = *type;
	}
	visibility.hasOverride = !item->backendAuthorOverride().isEmpty();
	visibility.originalMsgId = item->backendAuthorOriginalMsg();
	visibility.selfTalk = item->history()->peer->isSelf();
	visibility.incoming = !item->out() && !item->isService();
	visibility.info = item->backendAuthorInfo();
	return CoreShouldShowAuthor(visibility);
}

QString QuoteAuthorName(
		not_null<HistoryItem*> quoting,
		HistoryItem *resolved) {
	if (!OwnsSession(&quoting->history()->session())) {
		return {};
	} else if (resolved) {
		const auto from = resolved->displayFrom();
		return CoreAuthorDisplayName(
			from ? from->name() : resolved->author()->name(),
			resolved->backendAuthorOverride());
	}
	return CoreAuthorDisplayName(
		quoting->backendQuoteAuthorDisplayName(),
		quoting->backendQuoteAuthorOverride());
}

QColor SelfAvatarColor() {
	return GlobalSelfAvatarColor;
}

std::pair<QImage, QByteArray> PhotoImage(not_null<PhotoData*> photo) {
	if (!OwnsSession(&photo->session())) {
		return {};
	}
	return ReadPhotoFile(photo->id, PhotoFiles.value(qint64(photo->id)));
}

void FetchUrl(const QString &url, Fn<void(QByteArray, QString)> done) {
	if (!GlobalBridge) {
		done(QByteArray(), u"Delta Chat is not running."_q);
		return;
	}
	GlobalBridge->fetchUrl(url, std::move(done));
}

void FetchConnectivityHtml(
		not_null<Main::Session*> session,
		Fn<void(QString)> done) {
	if (!OwnsSession(session)) {
		done(QString());
		return;
	}
	const auto generation = AccountGeneration();
	const auto current = CaptureAccountGuard();
	const auto weak = base::make_weak(session);
	GlobalBridge->fetchConnectivityHtml([=](QString html) {
		if (!weak
			|| (current && !current())
			|| generation != AccountGeneration()
			|| !OwnsSession(weak.get())) {
			return;
		}
		done(html);
	});
}

void AnswerRequest(
		not_null<MTP::Instance*> instance,
		mtpRequestId requestId,
		const mtpBuffer &request) {
	if (instance->backend() == Main::AccountBackend::Core
		&& GlobalBridge
		&& &GlobalBridge->_session->mtp() == instance.get()) {
		GlobalBridge->answer(instance, requestId, request);
		return;
	}
	crl::on_main([=] {
		if (!instance->hasCallback(requestId)) {
			return;
		}
		auto response = MTP::Response();
		response.requestId = requestId;
		MTPRpcError(MTP_rpc_error(
			MTP_int(400),
			MTP_string("DELTA_NOT_SUPPORTED")
		)).write(response.reply);
		instance->processCallback(response);
	});
}

void AddContact(
		const QString &name,
		const QString &email,
		Fn<void(int, QString)> done) {
	if (!GlobalBridge) {
		done(0, u"Delta Chat is not running."_q);
		return;
	}
	GlobalBridge->addContact(name, email, std::move(done));
}

void RememberPendingFile(uint64 peer, int64 msg, const QString &path,
		const QString &filename, std::shared_ptr<void> owner, bool forceFile,
		std::shared_ptr<PreparedSend> preparation) {
	if (!path.isEmpty()) {
		PendingUploads.insert(PendingKey(peer, msg), {
			path, filename, std::move(owner), forceFile, std::move(preparation),
		});
	}
}

void ForgetPendingFile(uint64 peer, int64 msg) {
	PendingUploads.remove(PendingKey(peer, msg));
}

bool SendItemText(
		not_null<HistoryItem*> item,
		const QString &text,
		Fn<void(bool)> done) {
	if (!GlobalBridge
		|| !OwnsSession(&item->history()->session())
		|| text.trimmed().isEmpty()) {
		return false;
	}
	const auto peer = item->history()->peer;
	const auto userId = peer->isSelf() ? kSelfUserId : int(peer->id.value);
	const auto replyId = item->replyToId();
	const auto quotedId = (!replyId || IsClientMsgId(replyId))
		? 0
		: int(replyId.bare);
	const auto fullId = item->fullId();
	const auto weak = base::make_weak(&item->history()->session());
	const auto bridge = GlobalBridge;
	bridge->sendText(
		userId,
		text,
		quotedId,
		[=](int id, QString error) {
			const auto session = weak.get();
			if (!session) {
				if (done) {
					done(false);
				}
				return;
			}
			const auto success = ApplySendResult(bridge, session, fullId, id, error);
			if (done) done(success);
		});
	return true;
}

void SendReaction(int messageId, const QJsonArray &reactions) {
	if (!GlobalBridge) {
		return;
	}
	GlobalBridge->sendReaction(messageId, reactions);
}

bool CanRetryPreparedAttachment(not_null<HistoryItem*> item) {
	const auto bridge = GlobalBridge;
	if (!bridge || bridge->_switching || !bridge->_rpc->running()
		|| &item->history()->session() != bridge->_session.get()
		|| !item->hasFailed() || !IsClientMsgId(item->id)) {
		return false;
	}
	const auto prepared = PendingUploads.value(
		PendingKey(item->history()->peer->id.value, item->id.bare));
	const auto preparation = prepared.preparation;
	return preparation
		&& preparation->account == bridge->_accountId
		&& preparation->epoch == bridge->_dialogsEpoch
		&& !preparation->owned
		&& !preparation->finished
		&& !bridge->_drafts->sending(preparation->account, preparation->chat)
		&& QFileInfo(prepared.path).isFile();
}

void RetryPreparedAttachment(not_null<HistoryItem*> item, Fn<void(bool)> done) {
	if (!CanRetryPreparedAttachment(item)) return;
	const auto history = item->history();
	const auto current = CaptureAccountGuard();
	// Mark pending before dispatch so duplicate actions cannot start a send.
	item->retrySend();
	SendItemMedia(item, [=](bool sent) {
		if (!current || !current()) return;
		if (sent) history->setNotLoadedAtBottom();
		if (done) done(sent);
	});
}

bool SendItemMedia(not_null<HistoryItem*> item, Fn<void(bool)> done) {
	if (!GlobalBridge || !OwnsSession(&item->history()->session())) {
		return false;
	}
	const auto peer = item->history()->peer;
	const auto userId = peer->isSelf() ? kSelfUserId : int(peer->id.value);
	const auto pendingKey = PendingKey(peer->id.value, item->id.bare);
	const auto prepared = PendingUploads.value(pendingKey);
	auto path = prepared.path;
	if (path.isEmpty()) {
		if (const auto media = item->media()) {
			if (const auto document = media->document()) {
				path = document->filepath(true);
			}
		}
	}
	if (path.isEmpty() || !QFileInfo::exists(path)) {
		item->sendFailed();
		GlobalBridge->reportError(u"The prepared attachment is no longer available. Nothing was sent."_q);
		if (done) done(false);
		return true;
	}
	auto decoded = ::Images::Read({
		.path = path,
		.maxSize = QSize(1280, 1280),
		.returnContent = true,
	});
	if (!decoded.image.isNull()) {
		if (const auto media = item->media()) {
			if (const auto photo = media->photo()) {
				if (const auto view = photo->activeMediaView()) {
					view->set(
						Data::PhotoSize::Large,
						Data::PhotoSize::Large,
						decoded.image,
						decoded.content);
				} else {
					::KeepReadyPhoto(
						photo->id,
						decoded.image,
						decoded.content);
				}
				item->history()->owner().requestItemRepaint(item);
			}
		}
	}
	const auto caption = item->originalText().text;
	auto viewType = u"File"_q;
	const auto lower = path.toLower();
	const auto lowerName = prepared.filename.toLower();
	if (lower.endsWith(u".xdc"_q) || lowerName.endsWith(u".xdc"_q)) {
		viewType = u"Webxdc"_q;
	} else if (LooksLikeTgs(QString(), path, lowerName)
		|| LooksLikeWebmSticker(QString(), path, lowerName)) {
		viewType = u"Sticker"_q;
	} else if (LooksLikeGif(QString(), QString(), path, lowerName)) {
		viewType = u"Gif"_q;
	} else if (LooksLikeImage(QString(), QString(), path)) {
		viewType = u"Image"_q;
	} else if (LooksLikeVoice(QString(), QString(), path)) {
		viewType = u"Voice"_q;
	}
	if (const auto media = item->media()) {
		if (media->photo()) {
			viewType = u"Image"_q;
		} else if (const auto document = media->document()) {
			if (document->isVoiceMessage()) {
				viewType = u"Voice"_q;
			} else if (document->isVideoFile() || document->isVideoMessage()
				|| (document->isAnimation()
					&& LooksLikeVideo(QString(), document->mimeString(), path))) {
				viewType = u"Video"_q;
			}
		}
	}
	const auto replyId = item->replyToId();
	const auto quotedId = (!replyId || IsClientMsgId(replyId))
		? 0
		: int(replyId.bare);
	const auto fullId = item->fullId();
	const auto weak = base::make_weak(&item->history()->session());
	const auto bridge = GlobalBridge;
	const auto completed = [=](int id, QString error) {
		const auto session = weak.get();
		if (!session) {
			if (done) {
				done(false);
			}
			return;
		}
		// Capturing the preparation object keeps generated files alive until
		// Core has finished reading them, including across a profile switch.
		// Until Core owns a durable copy, rejection retains the local source.
		const auto owned = prepared.preparation && prepared.preparation->owned;
		if ((id > 0 && error.isEmpty()) || owned) {
			PendingUploads.remove(pendingKey);
		} else if (session->data().message(fullId)) {
			PendingUploads.insert(pendingKey, prepared);
		}
		if (owned) {
			const auto history = session->data().historyLoaded(fullId.peer);
			if (history) {
				history->clearLocalDraft({}, {});
				history->clearCloudDraft({}, {});
				if (id <= 0 && !prepared.preparation->saved.file.isEmpty()) {
					const auto &saved = prepared.preparation->saved;
					auto draft = Data::Draft(TextWithTags{ saved.text },
						FullReplyTo{ .messageId = saved.quotedMessageId > 0
							? FullMsgId(fullId.peer, MsgId(saved.quotedMessageId)) : FullMsgId() },
						SuggestOptions(), MessageCursor(), Data::WebPageDraft());
					history->createCloudDraft({}, {}, &draft);
				}
				history->applyCloudDraft({}, {});
			}
			if (id <= 0) {
				if (const auto local = session->data().message(fullId)) local->destroy();
				if (history) history->requestChatListMessage();
				session->data().sendHistoryChangeNotifications();
				bridge->reportError(u"The send was not confirmed. Check the chat and use the attachment button to review its saved draft."_q);
				if (done) done(false);
				return;
			}
		}
		const auto success = ApplySendResult(bridge, session, fullId, id, error);
		if (done) done(success);
	};
	if (prepared.preparation) {
		bridge->sendPreparedFile(prepared.preparation, ComposeDraft{
			caption, quotedId, path, prepared.filename,
			prepared.forceFile ? u"File"_q : viewType,
		}, completed);
	} else {
		bridge->sendFile(userId, path, caption,
			prepared.forceFile ? u"File"_q : viewType,
			quotedId, completed, prepared.filename);
	}
	return true;
}

void SetSelfAvatar(const QString &path, Fn<void(QString)> done) {
	if (!GlobalBridge) {
		if (done) {
			done(u"Delta Chat is not running."_q);
		}
		return;
	}
	GlobalBridge->setSelfAvatar(path, std::move(done));
}

void FindMessageIds(
		int userId,
		const QString &query,
		Fn<void(QVector<int>, QString)> done) {
	if (!GlobalBridge) {
		done({}, u"Delta Chat is not running."_q);
		return;
	}
	GlobalBridge->findMessageIds(userId, query, std::move(done));
}

void LoadSearchResults(
		const QVector<int> &ids,
		Fn<void(QVector<MTPMessage>, QVector<MTPUser>, QString)> done) {
	if (!GlobalBridge) {
		done({}, {}, u"Delta Chat is not running."_q);
		return;
	}
	GlobalBridge->loadSearchResults(ids, std::move(done));
}

void ExportProfileBackup(
		not_null<Main::Session*> session,
		const QString &destination,
		const QString &passphrase,
		Fn<void(QString, QString)> done) {
	if (Core::Quitting() || !OwnsSession(session)) {
		if (done) done({}, u"Backup export is not available."_q);
		return;
	}
	const auto bridge = GlobalBridge;
	const auto state = BackupExportStateFor(bridge->_rpc.get());
	if (state->busy || state->removingProfile) {
		if (done) done({}, u"A backup export or profile deletion is already in progress."_q);
		return;
	}
	const auto directory = CreateBackupExportDirectory(destination);
	if (directory.isEmpty()) {
		if (done) done({}, u"Could not create a private backup folder here. Choose another location."_q);
		return;
	}
	const auto weak = base::make_weak(session);
	ExportBackupFile(
		[rpc = bridge->_rpc](QString method, QJsonArray params, DeltaRpc::Callback callback) {
			CallOwnedDeltaRpc(rpc, method, params, std::move(callback));
		},
		state,
		bridge->_accountScope,
		bridge->_accountId,
		directory,
		passphrase,
		[weak, directory, done = std::move(done)](BackupExportResult result) {
			const auto session = weak.get();
			if (!session || !OwnsSession(session) || !done) return;
			done(directory, result.confirmed ? QString() : std::move(result.error));
		});
}

void ListTransports(
		not_null<Main::Session*> session,
		Fn<void(QJsonArray, QString)> done) {
	if (!OwnsSession(session)) {
		done({}, u"Delta Chat is not running."_q);
		return;
	}
	const auto generation = AccountGeneration();
	const auto current = CaptureAccountGuard();
	GlobalBridge->listTransports([=](QJsonArray transports, QString error) {
		if ((current && !current())
			|| generation != AccountGeneration()
			|| !OwnsSession(session)) {
			return;
		}
		done(std::move(transports), std::move(error));
	});
}

void UpdateTransport(const QJsonObject &transport, Fn<void(QString)> done) {
	if (!GlobalBridge) {
		if (done) {
			done(u"Delta Chat is not running."_q);
		}
		return;
	}
	GlobalBridge->updateTransport(transport, std::move(done));
}

void DeleteTransport(const QString &addr, Fn<void(QString)> done) {
	if (!GlobalBridge) {
		if (done) {
			done(u"Delta Chat is not running."_q);
		}
		return;
	}
	GlobalBridge->deleteTransport(addr, std::move(done));
}

void SetChatArchived(
		bool self,
		int userId,
		bool archived,
		Fn<void(QString)> done) {
	if (!GlobalBridge) {
		if (done) {
			done(u"Delta Chat is not running."_q);
		}
		return;
	}
	GlobalBridge->setChatArchived(self, userId, archived, std::move(done));
}

void SetChatPinned(
		bool self,
		int userId,
		bool pinned,
		Fn<void(QString)> done) {
	if (!GlobalBridge) {
		if (done) {
			done(u"Delta Chat is not running."_q);
		}
		return;
	}
	GlobalBridge->setChatPinned(self, userId, pinned, std::move(done));
}

void SendGifFile(
		not_null<PeerData*> peer,
		const QString &path,
		const QString &filename,
		Fn<void(QString)> done) {
	if (!GlobalBridge) {
		if (done) {
			done(u"Delta Chat is not running."_q);
		}
		return;
	}
	if (!peer->isUser()) {
		if (done) {
			done(u"Cannot send GIF to this chat."_q);
		}
		return;
	}
	const auto userId = peer->isSelf()
		? kSelfUserId
		: int(peerToUser(peer->id).bare);
	GlobalBridge->sendFile(
		userId,
		path,
		QString(),
		u"Gif"_q,
		0,
		[done = std::move(done)](int id, QString error) {
			if (done) {
				done(id > 0 && error.isEmpty()
					? QString()
					: (error.isEmpty() ? u"Could not send GIF."_q : error));
			}
		},
		filename);
}

void SendStickerFile(
		not_null<PeerData*> peer,
		const QString &path,
		const QString &filename,
		Fn<void(QString)> done) {
	if (!GlobalBridge) {
		if (done) {
			done(u"Delta Chat is not running."_q);
		}
		return;
	}
	if (!peer->isUser()) {
		if (done) {
			done(u"Cannot send sticker to this chat."_q);
		}
		return;
	}
	const auto userId = peer->isSelf()
		? kSelfUserId
		: int(peerToUser(peer->id).bare);
	GlobalBridge->sendFile(
		userId,
		path,
		QString(),
		u"Sticker"_q,
		0,
		[done = std::move(done)](int id, QString error) {
			if (done) {
				done(id > 0 && error.isEmpty()
					? QString()
					: (error.isEmpty() ? u"Could not send sticker."_q : error));
			}
		},
		filename);
}

QString CurrentAccountStickersDir() {
	const auto root = ResolveCoreAccountsPath();
	if (root.isEmpty()) {
		return QString();
	}
	const auto accountId = GlobalBridge ? GlobalBridge->_accountId : 0;
	if (accountId <= 0) {
		return QString();
	}
	return root + '/' + QString::number(accountId) + u"/stickers"_q;
}

void EditMessageText(int messageId, const QString &text, Fn<void(QString)> done) {
	if (!GlobalBridge) {
		if (done) {
			done(u"Delta Chat is not running."_q);
		}
		return;
	}
	GlobalBridge->editMessageText(messageId, text, std::move(done));
}

void AddTransportFromQr(const QString &qr, Fn<void(QString)> done) {
	if (!GlobalBridge) {
		if (done) {
			done(u"Delta Chat is not running."_q);
		}
		return;
	}
	GlobalBridge->addTransportFromQr(qr, std::move(done));
}

Fn<void()> StartSecondDevice(
		Fn<void(QString, QString)> ready,
		Fn<void(QString)> finished) {
	if (!GlobalBridge) {
		if (finished) finished(u"Delta Chat is not running."_q);
		return {};
	}
	return GlobalBridge->startSecondDevice(std::move(ready), std::move(finished));
}

void LoadInviteQr(
		Fn<void(QString, QString, QString, QString)> done) {
	if (!GlobalBridge) {
		done(QString(), QString(), QString(), u"Delta Chat is not running."_q);
		return;
	}
	GlobalBridge->loadInviteQr(std::move(done));
}

void JoinInviteQr(const QString &qr, Fn<void(QString)> done) {
	if (!GlobalBridge) {
		done(u"Delta Chat is not running."_q);
		return;
	}
	GlobalBridge->joinInviteQr(qr, std::move(done));
}

void AccountRequest(const QString &method, const QJsonArray &args,
		Fn<void(QJsonValue, QString)> done) {
	if (!GlobalBridge) { done({}, u"Delta Chat is not running."_q); return; }
	GlobalBridge->accountRequest(method, args, std::move(done));
}

void JoinInviteChat(const QString &qr, Fn<void(int, QString)> done) {
	if (!GlobalBridge) { done(0, u"Delta Chat is not running."_q); return; }
	GlobalBridge->joinInviteChat(qr, std::move(done));
}

void SetSelfName(const QString &name, Fn<void(QString)> done) {
	if (!GlobalBridge) {
		done(u"Delta Chat is not running."_q);
		return;
	}
	GlobalBridge->setConfig(u"displayname"_q, name, std::move(done));
}

void SetSelfAbout(const QString &about, Fn<void(QString)> done) {
	if (!GlobalBridge) {
		done(u"Delta Chat is not running."_q);
		return;
	}
	GlobalBridge->setConfig(u"selfstatus"_q, about, std::move(done));
}

void ListContacts(Fn<void(std::vector<ContactRow>, QString)> done, bool addressOnly) {
	if (!GlobalBridge) {
		done({}, u"Delta Chat is not running."_q);
		return;
	}
	GlobalBridge->listContacts(std::move(done), addressOnly);
}

void OpenContact(const ContactRow &contact, Fn<void(int, QString)> done) {
	if (!GlobalBridge) {
		done(0, u"Delta Chat is not running."_q);
		return;
	}
	GlobalBridge->openContact(contact, std::move(done));
}

void InspectGroupMember(
		int chatId,
		int contactId,
		Fn<void(ContactRow, uint64, QString)> done) {
	if (!GlobalBridge) {
		done({}, 0, u"No active account."_q);
		return;
	}
	const auto bridge = GlobalBridge;
	const auto guard = bridge->_alive;
	const auto epoch = bridge->_dialogsEpoch;
	InspectCoreGroupMember(
		[rpc = bridge->_rpc](QString method, QJsonArray params, DeltaRpc::Callback callback) {
			rpc->call(method, params, std::move(callback));
		},
		bridge->_accountScope,
		bridge->_accountId,
		chatId,
		contactId,
		[=](CoreGroupMemberProfile profile, QString error) {
			if (guard.expired() || epoch != bridge->_dialogsEpoch) {
				return;
			}
			auto row = ContactRow();
			row.id = profile.contactId;
			row.name = profile.name;
			row.address = profile.address;
			row.avatar = profile.avatar;
			row.lastSeen = profile.lastSeen;
			done(std::move(row), profile.profileUserId, std::move(error));
		});
}

bool RegisterContactForProfile(const ContactRow &contact) {
	const auto kind = CoreGroupClassifyMember(contact.id);
	if (!GlobalBridge
		|| kind == CoreGroupMemberKind::Invalid
		|| kind == CoreGroupMemberKind::Self) {
		return false;
	}
	const auto peerId = CoreGroupMemberProfileUserId(contact.id);
	if (!peerId) {
		return false;
	}
	auto stored = contact;
	if (stored.name.isEmpty()) {
		stored.name = stored.address;
	}
	if (stored.name.isEmpty()) {
		stored.name = CoreGroupMemberPlaceholder(contact.id);
	}
	if (stored.name.isEmpty()) {
		stored.name = u"Unknown sender"_q;
	}
	SenderContacts.insert(*peerId, stored);
	RememberSubtitle(int(*peerId), stored.lastSeen, stored.address);
	auto &owner = GlobalBridge->_session->data();
	owner.processUsers(MTP_vector<MTPUser>(
		1,
		MakeUser(*peerId, stored.name, false, stored.avatar)));
	const auto user = owner.user(UserId(*peerId));
	user->setName(stored.name, QString(), QString(), QString());
	const auto bridge = GlobalBridge;
	const auto guard = bridge->_alive;
	const auto epoch = bridge->_dialogsEpoch;
	const auto targetPeerId = *peerId;
	bridge->call(u"get_contact"_q, { bridge->_accountId, contact.id }, [=](QJsonObject reply) {
		if (guard.expired() || epoch != bridge->_dialogsEpoch || HasError(reply)) {
			return;
		}
		const auto status = reply.value(u"result"_q).toObject().value(u"status"_q).toString().trimmed();
		if (const auto loaded = bridge->_session->data().peerLoaded(peerFromUser(UserId(targetPeerId)))) {
			loaded->setAbout(status);
		}
	});
	return true;
}

void ShareContact(int contactId, int peerUserId, Fn<void(QString)> done) {
	if (!GlobalBridge) { done(u"Delta Chat is not running."_q); return; }
	GlobalBridge->shareContact(contactId, peerUserId, std::move(done));
}

void CreateGroup(
		const QString &name,
		const QString &description,
		const std::vector<int> &contactIds,
		const QString &imagePath,
		Fn<void(int, QString)> done) {
	if (!GlobalBridge) {
		done(0, u"Delta Chat is not running."_q);
		return;
	}
	GlobalBridge->createGroup(
		name,
		description,
		contactIds,
		imagePath,
		std::move(done));
}

void CreateChannel(const QString &name, Fn<void(int, QString)> done) {
	if (!GlobalBridge) {
		done(0, u"Delta Chat is not running."_q);
		return;
	}
	GlobalBridge->createNamedChat(true, name, std::move(done));
}

void CreateChannel(const QString &name, const QString &description,
		const QString &imagePath, Fn<void(int, QString)> done) {
	if (!GlobalBridge) { done(0, u"Delta Chat is not running."_q); return; }
	GlobalBridge->createGroup(name, description, {}, imagePath, std::move(done), true);
}

void SendChannelInvite(int channelUserId, int recipientUserId, Fn<void(QString)> done) {
	if (!GlobalBridge) { done(u"Delta Chat is not running."_q); return; }
	GlobalBridge->sendChannelInvite(channelUserId, recipientUserId, std::move(done));
}

void LoadChannelInvite(int userId, Fn<void(QString, QString, QString)> done) {
	if (!GlobalBridge) { done({}, {}, u"Delta Chat is not running."_q); return; }
	GlobalBridge->loadChannelInvite(userId, std::move(done));
}

void RemoveProfile(int accountId, Fn<void(QString)> done) {
	if (!GlobalBridge) {
		if (done) {
			done(u"Delta Chat is not running."_q);
		}
		return;
	}
	GlobalBridge->removeProfile(accountId, std::move(done));
}

void MoveProfileToTop(int accountId, Fn<void(QString)> done) {
	if (!GlobalBridge) {
		if (done) {
			done(u"Delta Chat is not running."_q);
		}
		return;
	}
	GlobalBridge->moveProfileToTop(accountId, std::move(done));
}

void SetProfilesOrder(const std::vector<int> &order, Fn<void(QString)> done) {
	if (!GlobalBridge) {
		if (done) {
			done(u"Delta Chat is not running."_q);
		}
		return;
	}
	GlobalBridge->setProfilesOrder(order, std::move(done));
}

void MarkProfileAllRead(int accountId, Fn<void(QString)> done) {
	if (!GlobalBridge) {
		if (done) {
			done(u"Delta Chat is not running."_q);
		}
		return;
	}
	GlobalBridge->markProfileAllRead(accountId, std::move(done));
}

void LoadProfileConfig(
		int accountId,
		const QString &key,
		Fn<void(QString, QString)> done) {
	if (!GlobalBridge) {
		if (done) {
			done({}, u"Delta Chat is not running."_q);
		}
		return;
	}
	GlobalBridge->loadProfileConfig(accountId, key, std::move(done));
}

void SaveProfileConfig(
		int accountId,
		const QString &key,
		const QString &value,
		Fn<void(QString)> done) {
	if (!GlobalBridge) {
		if (done) {
			done(u"Delta Chat is not running."_q);
		}
		return;
	}
	GlobalBridge->saveProfileConfig(accountId, key, value, std::move(done));
}

void ListProfiles(Fn<void(QJsonArray)> done) {
	if (!GlobalBridge) {
		if (done) {
			done({});
		}
		return;
	}
	GlobalBridge->listProfiles(std::move(done));
}

QJsonArray CachedProfiles() {
	return GlobalBridge ? GlobalBridge->cachedProfiles() : QJsonArray();
}

rpl::producer<int> ProfileUnreadCountValue(int accountId) {
	return ProfileActivityRevision.value() | rpl::map([=] {
		return GlobalBridge ? GlobalBridge->_profileActivity->unread(accountId) : 0;
	}) | rpl::distinct_until_changed();
}

rpl::producer<bool> ProfilePausedValue(int accountId) {
	return ProfileActivityRevision.value() | rpl::map([=] {
		return GlobalBridge && GlobalBridge->_profileActivity->paused(accountId);
	}) | rpl::distinct_until_changed();
}

void ToggleProfilePaused(int accountId, Fn<void(QString)> done) {
	if (!GlobalBridge) {
		done(u"Delta Chat is not running."_q);
		return;
	}
	const auto bridge = GlobalBridge;
	bridge->_profileActivity->togglePaused(accountId, [
		bridge, accountId, done = std::move(done)
	](QString error) {
		if (accountId == bridge->_accountId) {
			bridge->refreshConnectivity();
		}
		done(std::move(error));
	});
}

int TotalProfileUnreadCount() {
	return GlobalBridge ? GlobalBridge->_profileActivity->totalUnread() : 0;
}

int InactiveProfileUnreadCount() {
	return GlobalBridge ? GlobalBridge->_profileActivity->totalUnread()
		- GlobalBridge->_profileActivity->unread(GlobalBridge->_accountId) : 0;
}

rpl::producer<> ProfileActivityChanges() {
	return ProfileActivityRevision.changes() | rpl::to_empty;
}

void SwitchProfile(int accountId, Fn<void(QString)> done) {
	if (!GlobalBridge) {
		done(u"Delta Chat is not running."_q);
		return;
	}
	GlobalBridge->switchProfile(accountId, std::move(done));
}

void AddProfile(const QString &name, Fn<void(QString)> done) {
	if (!GlobalBridge) {
		done(u"Delta Chat is not running."_q);
		return;
	}
	GlobalBridge->addProfile(name, std::move(done));
}

void StartSession(
		not_null<Main::Account*> account,
		std::shared_ptr<DeltaRpc> rpc,
		int accountId,
		const QString &displayName) {
	const auto otherOwns = [=] {
		return GlobalBridge
			&& (!account->sessionExists()
				|| !OwnsSession(&account->session()));
	};
	const auto allowed = [=] {
		return Main::EvaluateCoreSessionStart({
			account->backend(),
			account->sessionExists(),
			otherOwns(),
		}) == Main::CoreSessionStartResult::Allowed;
	};
	if (!allowed()) {
		return;
	}
	crl::on_main(account.get(), [=] {
		if (!allowed() || account->sessionExists()) {
			return;
		}
		// WHY: The donor suggestion file has no Core account identity. Do not
		// import or persist reused peer IDs across Core profiles.
		account->local().useTransientSearchPeers();
		account->createSession(
			MakeUser(kSelfUserId, displayName, true),
			std::make_unique<Main::SessionSettings>());
		const auto session = &account->session();
		const auto bridge = session->lifetime().make_state<Bridge>(
			session,
			rpc,
			accountId,
			displayName);
		bridge->start();
	});
}

} // namespace Delta
