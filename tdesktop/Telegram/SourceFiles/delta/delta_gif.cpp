/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#include "delta/delta_gif.h"

#include "delta/delta_bridge.h"

#include "base/timer.h"
#include "chat_helpers/compose/compose_show.h"
#include "chat_helpers/tabbed_selector.h"
#include "data/data_document.h"
#include "data/data_peer.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "media/clip/media_clip_reader.h"
#include "styles/palette.h"
#include "styles/style_boxes.h"
#include "styles/style_chat_helpers.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_widgets.h"
#include "ui/controls/tabbed_search.h"
#include "ui/emoji_config.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/painter.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"

#include <QtCore/QBuffer>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QLocale>
#include <QtCore/QPointer>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>
#include <QtCore/QTemporaryFile>
#include <QtCore/QUrl>
#include <QtGui/QImageReader>
#include <QtGui/QMovie>
#include <QtGui/QPainterPath>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <algorithm>
#include <cmath>

namespace Delta {
namespace {

constexpr auto kMinQueryChars = 2;
constexpr auto kMaxQueryChars = 50;
constexpr auto kPageSize = 24;
constexpr auto kMaxAnswerBytes = qint64(4) << 20;
constexpr auto kMaxMediaBytes = qint64(16) << 20;
constexpr auto kBalancedGifBudget = qint64(940000);
constexpr auto kMaxStemChars = 40;
constexpr auto kSearchDebounceMs = crl::time(500);
constexpr auto kTileGap = 4;
constexpr auto kSidePad = 8;
constexpr auto kTileRadius = 8;
constexpr auto kHeaderHeight = 26;
constexpr auto kFooterHeight = 40;

enum class GifCategory {
	Saved,
	Trending,
	Love,
	Celebrate,
	ThumbsUp,
	Funny,
	Sad,
	Angry,
	Surprised,
};

struct CategorySpec {
	GifCategory category;
	const char *emoji;
	const char *title;
	const char *query;
};

constexpr CategorySpec kCategories[] = {
	{ GifCategory::Saved, "\xE2\xAD\x90", "Saved GIFs", nullptr },
	{ GifCategory::Trending, "\xF0\x9F\x94\xA5", "Trending", nullptr },
	{ GifCategory::Love, "\xE2\x9D\xA4\xEF\xB8\x8F", "Love", "love" },
	{ GifCategory::Celebrate, "\xF0\x9F\x8E\x89", "Celebrate", "celebrate" },
	{ GifCategory::ThumbsUp, "\xF0\x9F\x91\x8D", "Thumbs Up", "thumbs up" },
	{ GifCategory::Funny, "\xF0\x9F\x98\x82", "Funny", "funny" },
	{ GifCategory::Sad, "\xF0\x9F\x98\xA2", "Sad", "sad" },
	{ GifCategory::Angry, "\xF0\x9F\x98\xA0", "Angry", "angry" },
	{ GifCategory::Surprised, "\xF0\x9F\x98\xAE", "Surprised", "surprised" },
};

[[nodiscard]] rpl::event_stream<> &SavedGifsChangedStream() {
	static rpl::event_stream<> stream;
	return stream;
}

[[nodiscard]] QString SavedGifsDir() {
	const auto stickersDir = CurrentAccountStickersDir();
	if (!stickersDir.isEmpty()) {
		return QFileInfo(stickersDir).absolutePath() + u"/saved-gifs"_q;
	}
	const auto dataRoot = qEnvironmentVariable("XDG_DATA_HOME");
	const auto baseDir = !dataRoot.isEmpty()
		? dataRoot
		: QDir::homePath() + u"/.local/share"_q;
	return QDir(baseDir).filePath(u"deltagram/saved-gifs"_q);
}

[[nodiscard]] QByteArray GifFileSha256(const QString &path) {
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly)) {
		return {};
	}
	QCryptographicHash hash(QCryptographicHash::Sha256);
	hash.addData(&f);
	return hash.result();
}

[[nodiscard]] QFileInfoList ListSavedGifFiles() {
	const auto dirPath = SavedGifsDir();
	if (dirPath.isEmpty()) {
		return {};
	}
	QDir dir(dirPath);
	if (!dir.exists()) {
		return {};
	}
	QFileInfoList result;
	for (const auto &fi : dir.entryInfoList(QDir::Files, QDir::Time)) {
		const auto ext = fi.suffix().toLower();
		if (ext == u"gif"_q || ext == u"webp"_q || ext == u"mp4"_q || ext == u"webm"_q) {
			result.push_back(fi);
		}
	}
	return result;
}

struct GifSettingsData {
	bool loaded = false;
	bool enabled = false;
	QString apiKey;
	rpl::event_stream<> changed;
};

GifSettingsData &SettingsState() {
	static auto state = GifSettingsData();
	return state;
}

[[nodiscard]] QString SettingsPath() {
	const auto configRoot = qEnvironmentVariable("XDG_CONFIG_HOME");
	const auto baseDir = !configRoot.isEmpty()
		? configRoot
		: QDir::homePath() + u"/.config"_q;
	return QDir(baseDir).filePath(u"deltagram/gif_settings.json"_q);
}

void EnsureSettingsLoaded() {
	auto &state = SettingsState();
	if (state.loaded) {
		return;
	}
	state.loaded = true;
	QFile file(SettingsPath());
	if (!file.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto doc = QJsonDocument::fromJson(file.readAll());
	if (!doc.isObject()) {
		return;
	}
	const auto obj = doc.object();
	state.enabled = obj.value(u"enabled"_q).toBool(false);
	state.apiKey = obj.value(u"klipy_api_key"_q).toString().trimmed();
}

void SaveSettings() {
	auto &state = SettingsState();
	const auto path = SettingsPath();
	QDir().mkpath(QFileInfo(path).absolutePath());
	QJsonObject obj;
	obj.insert(u"enabled"_q, state.enabled);
	if (!state.apiKey.isEmpty()) {
		obj.insert(u"klipy_api_key"_q, state.apiKey);
	}
	QSaveFile file(path);
	if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
		file.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
		file.commit();
		QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
	}
}

[[nodiscard]] QString EffectiveApiKey() {
	EnsureSettingsLoaded();
	const auto &userKey = SettingsState().apiKey;
	if (!userKey.isEmpty()) {
		return userKey;
	}
#ifdef DELTAGRAM_KLIPY_KEY
	return QString::fromUtf8(DELTAGRAM_KLIPY_KEY).trimmed();
#else
	return QString();
#endif
}

[[nodiscard]] bool IsKlipyMediaHost(const QString &host) {
	const auto lower = host.toLower();
	if (!lower.endsWith(u".klipy.com"_q)) {
		return false;
	}
	const auto label = lower.left(lower.size() - 10); // strip ".klipy.com"
	if (!label.startsWith(u"static"_q)) {
		return false;
	}
	const auto suffix = label.mid(6);
	for (const auto ch : suffix) {
		if (!ch.isDigit()) {
			return false;
		}
	}
	return true;
}

[[nodiscard]] QUrl ValidateMediaUrl(const QString &raw) {
	const auto url = QUrl(raw, QUrl::StrictMode);
	if (!url.isValid()
		|| url.scheme() != u"https"_q
		|| url.port() != -1
		|| !url.userName().isEmpty()
		|| !url.password().isEmpty()
		|| url.hasFragment()
		|| !IsKlipyMediaHost(url.host())) {
		return QUrl();
	}
	return url;
}

[[nodiscard]] QNetworkRequest MakePrivacyRequest(const QUrl &url) {
	QNetworkRequest req(url);
	req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
	req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
	req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
	req.setRawHeader("User-Agent", QByteArray());
	req.setRawHeader("Accept", "application/json, image/gif, image/webp, */*;q=0.1");
	return req;
}

struct GifRendition {
	QUrl url;
	bool isGif = true;
	int width = 0;
	int height = 0;
	qint64 bytes = 0;
};

struct GifItem {
	QString id;
	QString title;
	GifRendition preview;
	std::vector<GifRendition> gifFiles;

	[[nodiscard]] const GifRendition *fileWithin(qint64 budget) const {
		const GifRendition *bestFit = nullptr;
		const GifRendition *smallest = nullptr;
		for (const auto &file : gifFiles) {
			if (!smallest || file.bytes < smallest->bytes) {
				smallest = &file;
			}
			if (file.bytes <= budget && (!bestFit || file.bytes > bestFit->bytes)) {
				bestFit = &file;
			}
		}
		return bestFit ? bestFit : smallest;
	}

	[[nodiscard]] QString fileName() const {
		QString stem;
		bool inWord = false;
		for (const auto ch : title) {
			if (ch.isLetterOrNumber()) {
				if (!inWord && !stem.isEmpty()) {
					stem.append(QLatin1Char('-'));
				}
				stem.append(ch.toLower());
				inWord = true;
			} else {
				inWord = false;
			}
		}
		if (stem.size() > kMaxStemChars) {
			stem.truncate(kMaxStemChars);
		}
		while (stem.endsWith(QLatin1Char('-'))) {
			stem.chop(1);
		}
		if (stem.isEmpty()) {
			stem = u"GIF"_q;
		}
		return stem + u".gif"_q;
	}
};

struct GifPage {
	std::vector<GifItem> items;
	bool hasMore = false;
};

[[nodiscard]] std::optional<GifRendition> ParseRendition(
		const QJsonObject &obj,
		bool isGif) {
	const auto url = ValidateMediaUrl(obj.value(u"url"_q).toString());
	if (!url.isValid()) {
		return std::nullopt;
	}
	const auto width = obj.value(u"width"_q).toInt();
	const auto height = obj.value(u"height"_q).toInt();
	const auto size = obj.value(u"size"_q).toInteger();
	if (width <= 0 || height <= 0 || size <= 0) {
		return std::nullopt;
	}
	return GifRendition{
		.url = url,
		.isGif = isGif,
		.width = width,
		.height = height,
		.bytes = qint64(size),
	};
}

[[nodiscard]] std::optional<GifPage> ParseKlipyPage(const QByteArray &raw) {
	const auto doc = QJsonDocument::fromJson(raw);
	if (!doc.isObject()) {
		return std::nullopt;
	}
	const auto dataObj = doc.object().value(u"data"_q).toObject();
	const auto arr = dataObj.value(u"data"_q).toArray();
	GifPage page;
	page.hasMore = dataObj.value(u"has_next"_q).toBool(false);

	const auto readQuality = [](const QJsonObject &fileObj, const QString &key) {
		std::pair<std::optional<GifRendition>, std::optional<GifRendition>> out;
		const auto qObj = fileObj.value(key).toObject();
		if (qObj.value(u"gif"_q).isObject()) {
			out.first = ParseRendition(qObj.value(u"gif"_q).toObject(), true);
		}
		if (qObj.value(u"webp"_q).isObject()) {
			out.second = ParseRendition(qObj.value(u"webp"_q).toObject(), false);
		}
		return out;
	};

	for (const auto &entryVal : arr) {
		const auto entryObj = entryVal.toObject();
		if (entryObj.value(u"type"_q).toString() != u"gif"_q) {
			continue;
		}
		const auto idVal = entryObj.value(u"id"_q);
		const auto idStr = idVal.isString()
			? idVal.toString()
			: QString::number(idVal.toInteger());
		if (idStr.isEmpty()) {
			continue;
		}
		const auto fileObj = entryObj.value(u"file"_q).toObject();
		const auto sm = readQuality(fileObj, u"sm"_q);
		const auto xs = readQuality(fileObj, u"xs"_q);
		const auto md = readQuality(fileObj, u"md"_q);
		const auto hd = readQuality(fileObj, u"hd"_q);

		// Prefer animated GIF for preview (guaranteed QMovie animation on Linux),
		// falling back to smallest available rendition in sm -> xs -> md -> hd.
		std::optional<GifRendition> preview;
		for (const auto &q : { sm, xs, md, hd }) {
			if (q.first) {
				preview = q.first;
				break;
			}
			if (q.second) {
				preview = q.second;
				break;
			}
		}
		if (!preview) {
			continue;
		}
		std::vector<GifRendition> gifFiles;
		for (const auto &q : { hd, md, sm, xs }) {
			if (q.first) {
				const auto dup = std::any_of(
					gifFiles.begin(),
					gifFiles.end(),
					[&](const GifRendition &existing) {
						return existing.url == q.first->url;
					});
				if (!dup) {
					gifFiles.push_back(*q.first);
				}
			}
		}
		if (gifFiles.empty()) {
			continue;
		}
		page.items.push_back(GifItem{
			.id = idStr,
			.title = entryObj.value(u"title"_q).toString(),
			.preview = *preview,
			.gifFiles = std::move(gifFiles),
		});
	}
	return page;
}

[[nodiscard]] QString NormalizeQuery(const QString &raw) {
	auto trimmed = raw.trimmed();
	if (trimmed.size() < kMinQueryChars) {
		return QString();
	}
	if (trimmed.size() > kMaxQueryChars) {
		trimmed.truncate(kMaxQueryChars);
		trimmed = trimmed.trimmed();
	}
	return trimmed;
}

[[nodiscard]] QUrl BuildKlipyUrl(
		const QString &apiKey,
		GifCategory category,
		const QString &searchQuery,
		int page) {
	const auto encodedKey = QString::fromUtf8(QUrl::toPercentEncoding(apiKey));
	auto locale = QLocale().name().section(QLatin1Char('_'), 0, 0).toLower();
	if (locale.isEmpty()) {
		locale = u"en"_q;
	}
	const auto encodedLocale = QString::fromUtf8(QUrl::toPercentEncoding(locale));

	QString endpoint = u"trending"_q;
	QString query;
	if (!searchQuery.isEmpty()) {
		endpoint = u"search"_q;
		query = searchQuery;
	} else if (category != GifCategory::Trending) {
		endpoint = u"search"_q;
		for (const auto &spec : kCategories) {
			if (spec.category == category && spec.query) {
				query = QString::fromUtf8(spec.query);
				break;
			}
		}
	}

	auto urlStr = u"https://api.klipy.com/api/v1/%1/gifs/%2?page=%3&per_page=%4&locale=%5&content_filter=medium"_q
		.arg(encodedKey)
		.arg(endpoint)
		.arg(page)
		.arg(kPageSize)
		.arg(encodedLocale);
	if (!query.isEmpty()) {
		urlStr += u"&q="_q + QString::fromUtf8(QUrl::toPercentEncoding(query));
	}
	return QUrl(urlStr);
}

class GifCategoryFooter final : public ChatHelpers::TabbedSelector::InnerFooter {
public:
	GifCategoryFooter(
		QWidget *parent,
		const style::EmojiPan &st,
		Fn<void(GifCategory)> onSelect)
	: InnerFooter(parent, st)
	, _onSelect(std::move(onSelect)) {
		setMouseTracking(true);
		resize(width(), kFooterHeight);
	}

	void setActiveCategory(std::optional<GifCategory> active) {
		if (_active != active) {
			_active = active;
			update();
		}
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		QPainter p(this);
		p.fillRect(rect(), st().categoriesBg);
		const auto count = int(std::size(kCategories));
		if (count <= 0 || width() <= 0) {
			return;
		}
		const auto cellW = float64(width()) / count;
		const auto esize = Ui::Emoji::GetSizeNormal();
		const auto dpr = style::DevicePixelRatio();
		const auto pixelSize = float64(esize) / dpr;
		auto hq = PainterHighQualityEnabler(p);
		auto font = st::normalFont->f;
		font.setPixelSize(16);
		p.setFont(font);
		for (auto i = 0; i < count; ++i) {
			const auto x = int(std::round(i * cellW));
			const auto w = int(std::round((i + 1) * cellW)) - x;
			const auto cell = QRect(x, 0, w, height());
			const auto cx = cell.x() + cell.width() * 0.5;
			const auto cy = cell.y() + cell.height() * 0.5;
			const auto isActive = _active && (*_active == kCategories[i].category);
			const auto isHovered = (_hovered == i);
			if (isActive || isHovered) {
				const auto pill = QRect(
					int(std::round(cx - 16.)),
					int(std::round(cy - 16.)),
					32,
					32);
				p.setPen(Qt::NoPen);
				p.setBrush(isActive ? st::emojiPanCategories : st::windowBgOver);
				p.drawEllipse(pill);
				if (isActive) {
					p.setOpacity(0.18);
					p.setBrush(st::windowBgActive);
					p.drawEllipse(pill);
					p.setOpacity(1.);
				}
			}
			const auto emojiText = QString::fromUtf8(kCategories[i].emoji);
			if (const auto emoji = Ui::Emoji::Find(emojiText)) {
				Ui::Emoji::Draw(
					p,
					emoji,
					esize,
					int(std::round(cx - pixelSize * 0.5)),
					int(std::round(cy - pixelSize * 0.5)));
			} else {
				p.setPen(st::windowFg);
				p.drawText(cell, Qt::AlignCenter, emojiText);
			}
		}
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		const auto idx = indexAt(e->pos());
		if (_hovered != idx) {
			_hovered = idx;
			setCursor(idx >= 0 ? style::cur_pointer : style::cur_default);
			if (idx >= 0) {
				setToolTip(QString::fromUtf8(kCategories[idx].title));
			} else {
				setToolTip(QString());
			}
			update();
		}
	}

	void leaveEventHook(QEvent *e) override {
		if (_hovered != -1) {
			_hovered = -1;
			setCursor(style::cur_default);
			update();
		}
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton) {
			_pressed = indexAt(e->pos());
		}
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		if (e->button() == Qt::LeftButton && _pressed >= 0) {
			const auto idx = indexAt(e->pos());
			const auto pressed = base::take(_pressed);
			if (idx == pressed && idx < int(std::size(kCategories)) && _onSelect) {
				_onSelect(kCategories[idx].category);
			}
		}
	}

private:
	[[nodiscard]] int indexAt(QPoint pos) const {
		const auto count = int(std::size(kCategories));
		if (count <= 0 || width() <= 0 || !rect().contains(pos)) {
			return -1;
		}
		return std::clamp(int((pos.x() * count) / width()), 0, count - 1);
	}

	Fn<void(GifCategory)> _onSelect;
	std::optional<GifCategory> _active = GifCategory::Trending;
	int _hovered = -1;
	int _pressed = -1;
};

struct Tile {
	GifItem item;
	QString localPath;
	QRect rect;
	QByteArray previewData;
	std::unique_ptr<QBuffer> buffer;
	std::unique_ptr<QMovie> movie;
	Media::Clip::ReaderPointer clip;
	QImage currentFrame;
	QPointer<QNetworkReply> reply;
	bool previewStarted = false;
	bool previewFailed = false;
};

} // namespace

bool GifSearchEnabled() {
	EnsureSettingsLoaded();
	return SettingsState().enabled;
}

void SetGifSearchEnabled(bool enabled) {
	EnsureSettingsLoaded();
	auto &state = SettingsState();
	if (state.enabled == enabled) {
		return;
	}
	state.enabled = enabled;
	SaveSettings();
	state.changed.fire({});
}

QString KlipyApiKey() {
	return EffectiveApiKey();
}

void SetKlipyApiKey(const QString &key) {
	EnsureSettingsLoaded();
	auto &state = SettingsState();
	const auto trimmed = key.trimmed();
	if (state.apiKey == trimmed) {
		return;
	}
	state.apiKey = trimmed;
	SaveSettings();
	state.changed.fire({});
}

bool HasKlipyApiKey() {
	return !EffectiveApiKey().isEmpty();
}

QString MaskedKlipyApiKey() {
	EnsureSettingsLoaded();
	const auto &key = SettingsState().apiKey;
	if (key.isEmpty()) {
		return QString();
	}
	const auto tail = key.size() > 4 ? key.right(4) : key;
	return QString::fromUtf8("\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2") + tail;
}

rpl::producer<> GifSettingsChanged() {
	return SettingsState().changed.events();
}

void ShowKlipyApiKeyBox(std::shared_ptr<Ui::Show> show, Fn<void()> saved) {
	if (!show) {
		return;
	}
	EnsureSettingsLoaded();
	const auto currentKey = SettingsState().apiKey;
	show->showBox(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"KLIPY API Key"_q));
		box->addRow(
			object_ptr<Ui::FlatLabel>(
				box,
				u"Enter your KLIPY API key to search and send GIFs. Leave empty to clear your saved key."_q,
				st::boxLabel),
			st::boxRowPadding);
		const auto field = box->addRow(
			object_ptr<Ui::InputField>(
				box,
				st::defaultInputField,
				rpl::single(u"KLIPY API key"_q),
				currentKey),
			st::boxRowPadding);
		const auto submit = [=] {
			SetKlipyApiKey(field->getLastText().trimmed());
			if (saved) {
				saved();
			}
			box->closeBox();
		};
		field->submits() | rpl::on_next(submit, field->lifetime());
		box->setFocusCallback([=] {
			field->setFocusFast();
		});
		box->addButton(tr::lng_settings_save(), submit);
		box->addButton(tr::lng_cancel(), [=] {
			box->closeBox();
		});
	}));
}

struct GifPickerWidget::Impl {
	explicit Impl(
		not_null<GifPickerWidget*> owner,
		std::shared_ptr<ChatHelpers::Show> show)
	: owner(owner)
	, show(std::move(show))
	, nam(std::make_unique<QNetworkAccessManager>())
	, category(!ListSavedGifFiles().isEmpty()
		? GifCategory::Saved
		: GifCategory::Trending)
	, searchTimer([=] { triggerSearch(); }) {
	}

	~Impl() {
		abortAllRequests();
	}

	not_null<GifPickerWidget*> owner;
	std::shared_ptr<ChatHelpers::Show> show;
	std::unique_ptr<QNetworkAccessManager> nam;
	QPointer<GifCategoryFooter> footer;
	std::unique_ptr<Ui::TabbedSearch> search;
	QPointer<Ui::RoundButton> primaryBtn;
	QPointer<Ui::RoundButton> secondaryBtn;
	QPointer<Ui::RoundButton> retryBtn;
	PeerData *targetPeer = nullptr;
	int accountGen = 0;

	GifCategory category = GifCategory::Trending;
	QString activeSearch;
	QString pendingSearch;
	base::Timer searchTimer;

	std::vector<std::unique_ptr<Tile>> tiles;
	int hoveredIndex = -1;
	int pressedIndex = -1;
	int nextPage = 1;
	bool hasMore = false;
	bool loadingPage = false;
	bool downloadingGif = false;
	bool shown = false;
	QString errorMessage;
	int contentHeight = 320;
	int layoutWidth = 0;

	QPointer<QNetworkReply> pageReply;
	QPointer<QNetworkReply> downloadReply;
	base::unique_qptr<Ui::PopupMenu> menu;
	rpl::event_stream<> cancelStream;

	[[nodiscard]] bool isShowingSaved() const {
		return (category == GifCategory::Saved) && activeSearch.isEmpty();
	}

	[[nodiscard]] bool isOnlineReady() const {
		return HasKlipyApiKey() && GifSearchEnabled();
	}

	[[nodiscard]] bool isReadyToLoad() const {
		return isShowingSaved() || isOnlineReady();
	}

	void abortAllRequests() {
		searchTimer.cancel();
		if (pageReply) {
			pageReply->abort();
			pageReply->deleteLater();
			pageReply = nullptr;
		}
		if (downloadReply) {
			downloadReply->abort();
			downloadReply->deleteLater();
			downloadReply = nullptr;
		}
		for (auto &tile : tiles) {
			if (tile->reply) {
				tile->reply->abort();
				tile->reply->deleteLater();
				tile->reply = nullptr;
			}
			if (tile->movie) {
				tile->movie->stop();
			}
			tile->clip = {};
		}
		loadingPage = false;
		downloadingGif = false;
	}

	void clearTiles() {
		for (auto &tile : tiles) {
			if (tile->reply) {
				tile->reply->abort();
				tile->reply->deleteLater();
			}
			if (tile->movie) {
				tile->movie->stop();
			}
			tile->clip = {};
		}
		tiles.clear();
		hoveredIndex = -1;
		pressedIndex = -1;
		nextPage = 1;
		hasMore = false;
	}

	void setMoviesPaused(bool paused) {
		for (auto &tile : tiles) {
			if (tile->movie) {
				tile->movie->setPaused(paused);
			}
		}
	}

	[[nodiscard]] QString sectionTitle() const {
		if (!activeSearch.isEmpty()) {
			return u"Search Results"_q;
		}
		for (const auto &spec : kCategories) {
			if (spec.category == category) {
				return QString::fromUtf8(spec.title);
			}
		}
		return u"Trending"_q;
	}

	[[nodiscard]] int searchTopHeight() const {
		return search ? search->height() : 0;
	}

	void ensureControls() {
		if (isOnlineReady() && !search) {
			search = std::make_unique<Ui::TabbedSearch>(
				owner.get(),
				owner->st(),
				Ui::SearchDescriptor{
					.st = owner->st().search,
					.groups = rpl::single(std::vector<Ui::EmojiGroup>()),
				});
			search->queryValue(
			) | rpl::skip(1) | rpl::on_next([=](std::vector<QString> &&query) {
				QString joined;
				for (const auto &part : query) {
					if (!part.isEmpty()) {
						if (!joined.isEmpty()) joined += QLatin1Char(' ');
						joined += part;
					}
				}
				onSearchQueryChanged(joined);
			}, owner->lifetime());
		} else if (!isOnlineReady() && search) {
			search.reset();
		}
		if (!primaryBtn) {
			primaryBtn = Ui::CreateChild<Ui::RoundButton>(
				owner.get(),
				rpl::single(u"Turn On"_q),
				st::defaultActiveButton);
			primaryBtn->setClickedCallback([=] {
				if (!HasKlipyApiKey()) {
					openApiKeyDialog(true);
				} else {
					SetGifSearchEnabled(true);
				}
			});
		}
		if (!secondaryBtn) {
			secondaryBtn = Ui::CreateChild<Ui::RoundButton>(
				owner.get(),
				rpl::single(u"API Key"_q),
				st::defaultLightButton);
			secondaryBtn->setClickedCallback([=] {
				openApiKeyDialog(false);
			});
		}
		if (!retryBtn) {
			retryBtn = Ui::CreateChild<Ui::RoundButton>(
				owner.get(),
				rpl::single(u"Try Again"_q),
				st::defaultActiveButton);
			retryBtn->setClickedCallback([=] {
				reloadCurrent();
			});
		}
	}

	void openApiKeyDialog(bool enableAfterSave) {
		const auto weak = base::make_weak(owner.get());
		ShowKlipyApiKeyBox(show, [=] {
			if (enableAfterSave && HasKlipyApiKey()) {
				SetGifSearchEnabled(true);
			}
			if (weak) {
				syncUiState();
			}
		});
	}

	void onSearchQueryChanged(const QString &raw) {
		const auto normalized = NormalizeQuery(raw);
		if (raw.trimmed().isEmpty()) {
			searchTimer.cancel();
			pendingSearch.clear();
			if (!activeSearch.isEmpty()) {
				activeSearch.clear();
				if (footer) {
					footer->setActiveCategory(category);
				}
				reloadCurrent();
			}
			return;
		}
		if (normalized.isEmpty()) {
			searchTimer.cancel();
			return;
		}
		pendingSearch = normalized;
		searchTimer.callOnce(kSearchDebounceMs);
	}

	void triggerSearch() {
		const auto normalized = NormalizeQuery(pendingSearch);
		if (normalized.isEmpty()) {
			return;
		}
		if (normalized == activeSearch && !tiles.empty() && errorMessage.isEmpty()) {
			return;
		}
		activeSearch = normalized;
		if (footer) {
			footer->setActiveCategory(std::nullopt);
		}
		reloadCurrent();
	}

	void selectCategory(GifCategory next) {
		searchTimer.cancel();
		activeSearch.clear();
		pendingSearch.clear();
		if (search) {
			search->cancel();
		}
		category = next;
		if (footer) {
			footer->setActiveCategory(category);
		}
		if (isReadyToLoad()) {
			reloadCurrent();
		} else {
			syncUiState();
		}
	}

	void syncUiState() {
		ensureControls();
		const auto hasKey = HasKlipyApiKey();
		const auto onlineReady = isOnlineReady();
		const auto hasSaved = !ListSavedGifFiles().isEmpty();
		if (!onlineReady && hasSaved && category != GifCategory::Saved) {
			category = GifCategory::Saved;
		} else if (!hasSaved && onlineReady && category == GifCategory::Saved) {
			category = GifCategory::Trending;
		}
		const auto ready = isReadyToLoad();

		if (footer) {
			footer->setVisible(onlineReady || hasSaved);
			footer->setActiveCategory(
				activeSearch.isEmpty() ? std::make_optional(category) : std::nullopt);
		}
		if (!ready) {
			abortAllRequests();
			clearTiles();
			errorMessage.clear();
			if (primaryBtn) {
				primaryBtn->setText(rpl::single(hasKey ? u"Turn On"_q : u"Set API Key"_q));
				primaryBtn->setVisible(true);
			}
			if (secondaryBtn) {
				secondaryBtn->setVisible(hasKey);
			}
			if (retryBtn) {
				retryBtn->setVisible(false);
			}
		} else {
			if (primaryBtn) {
				primaryBtn->setVisible(false);
			}
			if (secondaryBtn) {
				secondaryBtn->setVisible(false);
			}
			if (retryBtn) {
				retryBtn->setVisible(!errorMessage.isEmpty() && tiles.empty());
			}
			if (shown && tiles.empty() && !loadingPage && errorMessage.isEmpty()) {
				reloadCurrent();
			}
		}
		relayout(owner->width());
		owner->update();
	}

	void reloadCurrent() {
		if (!isReadyToLoad()) {
			return;
		}
		if (pageReply) {
			pageReply->abort();
			pageReply->deleteLater();
			pageReply = nullptr;
		}
		clearTiles();
		errorMessage.clear();
		loadingPage = false;
		if (retryBtn) {
			retryBtn->setVisible(false);
		}
		owner->scrollTo(0);
		if (isShowingSaved()) {
			loadSavedGifs();
			return;
		}
		fetchPage(1);
	}

	void loadSavedGifs() {
		clearTiles();
		for (const auto &fi : ListSavedGifFiles()) {
			auto tile = std::make_unique<Tile>();
			tile->localPath = fi.absoluteFilePath();
			tile->item.id = tile->localPath;
			tile->item.title = fi.completeBaseName();
			QImageReader reader(tile->localPath);
			const auto sz = reader.size();
			tile->item.preview.width = sz.isValid() ? sz.width() : 320;
			tile->item.preview.height = sz.isValid() ? sz.height() : 240;
			tiles.push_back(std::move(tile));
		}
		hasMore = false;
		relayout(owner->width());
		startVisiblePreviews();
		owner->update();
	}

	void fetchPage(int page) {
		if (!isReadyToLoad() || loadingPage) {
			return;
		}
		const auto key = EffectiveApiKey();
		if (key.isEmpty()) {
			syncUiState();
			return;
		}
		loadingPage = true;
		if (search) {
			search->setLoading(true);
		}
		errorMessage.clear();
		if (retryBtn) {
			retryBtn->setVisible(false);
		}

		const auto url = BuildKlipyUrl(key, category, activeSearch, page);
		auto *reply = nam->get(MakePrivacyRequest(url));
		pageReply = reply;

		const auto weak = base::make_weak(owner.get());
		QObject::connect(reply, &QNetworkReply::finished, owner.get(), [=] {
			if (!weak || pageReply != reply) {
				reply->deleteLater();
				return;
			}
			pageReply = nullptr;
			loadingPage = false;
			if (search) {
				search->setLoading(false);
			}

			const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
			const auto netErr = reply->error();
			const auto body = (netErr == QNetworkReply::NoError && reply->bytesAvailable() <= kMaxAnswerBytes)
				? reply->readAll()
				: QByteArray();
			reply->deleteLater();

			if (status == 429) {
				errorMessage = u"GIF search is busy. Try again in a few minutes."_q;
			} else if (netErr != QNetworkReply::NoError || status < 200 || status >= 300) {
				errorMessage = u"Couldn't load GIFs. Check your KLIPY API key or connection."_q;
			} else if (auto parsed = ParseKlipyPage(body)) {
				hasMore = parsed->hasMore;
				nextPage = page + 1;
				for (auto &item : parsed->items) {
					const auto dup = std::any_of(
						tiles.begin(),
						tiles.end(),
						[&](const std::unique_ptr<Tile> &existing) {
							return existing->item.id == item.id;
						});
					if (dup) {
						continue;
					}
					auto tile = std::make_unique<Tile>();
					tile->item = std::move(item);
					tiles.push_back(std::move(tile));
				}
			} else {
				errorMessage = u"Couldn't read GIF results from KLIPY."_q;
			}

			if (retryBtn) {
				retryBtn->setVisible(!errorMessage.isEmpty() && tiles.empty());
			}
			relayout(owner->width());
			startVisiblePreviews();
			owner->update();
		});
		owner->update();
	}

	void relayout(int w) {
		if (w <= 0) {
			return;
		}
		layoutWidth = w;
		ensureControls();

		if (!isReadyToLoad()) {
			const auto minH = std::max(owner->minimalHeight(), 260);
			contentHeight = minH;
			const auto btnY = (minH / 2) + 44;
			if (HasKlipyApiKey()) {
				const auto gap = 8;
				primaryBtn->resizeToWidth(110);
				secondaryBtn->resizeToWidth(100);
				const auto totalW = primaryBtn->width() + gap + secondaryBtn->width();
				const auto startX = (w - totalW) / 2;
				primaryBtn->moveToLeft(startX, btnY, w);
				secondaryBtn->moveToLeft(startX + primaryBtn->width() + gap, btnY, w);
			} else {
				primaryBtn->resizeToWidth(140);
				primaryBtn->moveToLeft((w - primaryBtn->width()) / 2, btnY, w);
			}
			owner->resize(w, contentHeight);
			return;
		}

		const auto gridTop = searchTopHeight() + kHeaderHeight;
		if (tiles.empty()) {
			contentHeight = std::max(owner->minimalHeight(), 260);
			if (retryBtn && retryBtn->isVisible()) {
				retryBtn->resizeToWidth(120);
				retryBtn->moveToLeft((w - retryBtn->width()) / 2, (contentHeight / 2) + 28, w);
			}
			owner->resize(w, contentHeight);
			return;
		}

		const auto availW = std::max(w - 2 * kSidePad - kTileGap, 40);
		const auto colW = availW / 2;
		int colY[2] = { gridTop, gridTop };

		for (auto &tile : tiles) {
			const auto col = (colY[0] <= colY[1]) ? 0 : 1;
			const auto rawRatio = (tile->item.preview.width > 0 && tile->item.preview.height > 0)
				? (double(tile->item.preview.height) / double(tile->item.preview.width))
				: 0.75;
			const auto clampedRatio = std::clamp(rawRatio, 0.4, 2.5);
			const auto tileH = std::max(40, int(std::round(colW * clampedRatio)));
			const auto x = kSidePad + col * (colW + kTileGap);
			tile->rect = QRect(x, colY[col], colW, tileH);
			colY[col] += tileH + kTileGap;
		}

		const auto gridBottom = std::max(colY[0], colY[1]) + 28; // room for "Powered by KLIPY"
		contentHeight = std::max(owner->minimalHeight(), gridBottom);
		owner->resize(w, contentHeight);
	}

	void startVisiblePreviews() {
		if (!shown || !isReadyToLoad()) {
			return;
		}
		const auto top = owner->getVisibleTop() - 200;
		const auto bottom = owner->getVisibleBottom() + 300;
		const auto weak = base::make_weak(owner.get());

		for (auto i = 0; i < int(tiles.size()); ++i) {
			auto *tile = tiles[i].get();
			if (tile->previewStarted || tile->previewFailed) {
				continue;
			}
			if (tile->rect.bottom() < top || tile->rect.top() > bottom) {
				continue;
			}
			tile->previewStarted = true;
			if (!tile->localPath.isEmpty()) {
				const auto tileId = tile->item.id;
				const auto ext = QFileInfo(tile->localPath).suffix().toLower();
				if (ext == u"mp4"_q || ext == u"webm"_q) {
					tile->clip = Media::Clip::MakeReader(
						Core::FileLocation(tile->localPath),
						QByteArray(),
						[=](Media::Clip::Notification n) {
							if (!weak) {
								return;
							}
							const auto fit = std::find_if(
								tiles.begin(),
								tiles.end(),
								[&](const std::unique_ptr<Tile> &x) { return x->item.id == tileId; });
							if (fit == tiles.end() || !(*fit)->clip) {
								return;
							}
							auto *t = fit->get();
							if (n == Media::Clip::Notification::Reinit) {
								if (t->clip->state() == Media::Clip::State::Error) {
									t->clip.setBad();
									t->previewFailed = true;
									return;
								}
								if (t->clip->ready() && !t->clip->started()) {
									const auto cw = t->clip->width();
									const auto ch = t->clip->height();
									if (cw > 0 && ch > 0
										&& (t->item.preview.width != cw || t->item.preview.height != ch)) {
										t->item.preview.width = cw;
										t->item.preview.height = ch;
										relayout(owner->width());
									}
									t->clip->start({
										.frame = t->rect.size(),
										.outer = t->rect.size(),
									});
									owner->update(t->rect);
								}
							} else if (n == Media::Clip::Notification::Repaint) {
								owner->update(t->rect);
							}
						});
					continue;
				}
				tile->movie = std::make_unique<QMovie>(tile->localPath);
				tile->movie->setCacheMode(QMovie::CacheNone);
				if (tile->movie->isValid()) {
					QObject::connect(tile->movie.get(), &QMovie::frameChanged, owner.get(), [=] {
						if (!weak) return;
						const auto fit = std::find_if(
							tiles.begin(),
							tiles.end(),
							[&](const std::unique_ptr<Tile> &x) { return x->item.id == tileId; });
						if (fit != tiles.end() && (*fit)->movie) {
							(*fit)->currentFrame = (*fit)->movie->currentImage();
							owner->update((*fit)->rect);
						}
					});
					tile->movie->start();
					if (!shown) {
						tile->movie->setPaused(true);
					}
					tile->currentFrame = tile->movie->currentImage();
					owner->update(tile->rect);
				} else {
					tile->currentFrame.load(tile->localPath);
					tile->movie.reset();
					owner->update(tile->rect);
				}
				continue;
			}
			auto *reply = nam->get(MakePrivacyRequest(tile->item.preview.url));
			tile->reply = reply;
			const auto tileId = tile->item.id;
			QObject::connect(reply, &QNetworkReply::finished, owner.get(), [=] {
				if (!weak) {
					reply->deleteLater();
					return;
				}
				const auto it = std::find_if(
					tiles.begin(),
					tiles.end(),
					[&](const std::unique_ptr<Tile> &t) {
						return t->item.id == tileId;
					});
				if (it == tiles.end() || (*it)->reply != reply) {
					reply->deleteLater();
					return;
				}
				auto *t = it->get();
				t->reply = nullptr;
				const auto ok = (reply->error() == QNetworkReply::NoError)
					&& (reply->bytesAvailable() <= kMaxMediaBytes);
				const auto bytes = ok ? reply->readAll() : QByteArray();
				reply->deleteLater();
				if (bytes.isEmpty()) {
					t->previewFailed = true;
					return;
				}
				t->previewData = bytes;
				t->buffer = std::make_unique<QBuffer>(&t->previewData);
				t->buffer->open(QIODevice::ReadOnly);
				t->movie = std::make_unique<QMovie>(t->buffer.get());
				t->movie->setCacheMode(QMovie::CacheNone);
				if (t->movie->isValid()) {
					QObject::connect(t->movie.get(), &QMovie::frameChanged, owner.get(), [=] {
						if (!weak) return;
						const auto fit = std::find_if(
							tiles.begin(),
							tiles.end(),
							[&](const std::unique_ptr<Tile> &x) { return x->item.id == tileId; });
						if (fit != tiles.end() && (*fit)->movie) {
							(*fit)->currentFrame = (*fit)->movie->currentImage();
							owner->update((*fit)->rect);
						}
					});
					t->movie->start();
					if (!shown) {
						t->movie->setPaused(true);
					}
					t->currentFrame = t->movie->currentImage();
					owner->update(t->rect);
				} else {
					t->currentFrame.loadFromData(t->previewData);
					t->movie.reset();
					t->buffer.reset();
					owner->update(t->rect);
				}
			});
		}
	}

	void checkLoadMore() {
		if (!shown || !isReadyToLoad() || loadingPage || !hasMore || tiles.empty()) {
			return;
		}
		if (owner->getVisibleBottom() + 240 >= contentHeight) {
			fetchPage(nextPage);
		}
	}

	void sendTile(int index) {
		if (downloadingGif || index < 0 || index >= int(tiles.size())) {
			return;
		}
		if (!targetPeer) {
			if (show) {
				show->showToast(u"Open a chat to send a GIF."_q);
			}
			return;
		}
		if (!tiles[index]->localPath.isEmpty()) {
			const auto peer = targetPeer;
			const auto localPath = tiles[index]->localPath;
			const auto fileName = QFileInfo(localPath).fileName();
			const auto weak = base::make_weak(owner.get());
			SendGifFile(peer, localPath, fileName, [=](QString error) {
				if (!error.isEmpty()) {
					if (show) {
						show->showToast(error);
					}
					return;
				}
				if (weak) {
					cancelStream.fire({});
				}
			});
			return;
		}
		const auto &item = tiles[index]->item;
		const auto *rendition = item.fileWithin(kBalancedGifBudget);
		if (!rendition || !rendition->url.isValid()) {
			if (show) {
				show->showToast(u"Couldn't download the GIF."_q);
			}
			return;
		}

		downloadingGif = true;
		const auto peer = targetPeer;
		const auto fileName = item.fileName();
		auto *reply = nam->get(MakePrivacyRequest(rendition->url));
		downloadReply = reply;
		const auto weak = base::make_weak(owner.get());

		QObject::connect(reply, &QNetworkReply::finished, owner.get(), [=] {
			if (!weak || downloadReply != reply) {
				reply->deleteLater();
				return;
			}
			downloadReply = nullptr;
			downloadingGif = false;

			const auto ok = (reply->error() == QNetworkReply::NoError)
				&& (reply->bytesAvailable() <= kMaxMediaBytes);
			const auto bytes = ok ? reply->readAll() : QByteArray();
			reply->deleteLater();

			if (bytes.isEmpty()) {
				if (show) {
					show->showToast(u"Couldn't download the GIF."_q);
				}
				return;
			}

			const auto tempFile = std::make_shared<QTemporaryFile>(
				QDir::tempPath() + u"/deltagram-gif-XXXXXX.gif"_q);
			if (!tempFile->open()
				|| tempFile->write(bytes) != bytes.size()
				|| !tempFile->flush()) {
				if (show) {
					show->showToast(u"Couldn't save the GIF."_q);
				}
				return;
			}
			const auto tempPath = tempFile->fileName();
			SendGifFile(peer, tempPath, fileName, [=](QString error) {
				(void)tempFile;
				if (!error.isEmpty()) {
					if (show) {
						show->showToast(error);
					}
					return;
				}
				if (weak) {
					cancelStream.fire({});
				}
			});
		});
	}

	[[nodiscard]] int tileAt(QPoint pos) const {
		for (auto i = 0; i < int(tiles.size()); ++i) {
			if (tiles[i]->rect.contains(pos)) {
				return i;
			}
		}
		return -1;
	}
};

GifPickerWidget::GifPickerWidget(
	QWidget *parent,
	std::shared_ptr<ChatHelpers::Show> show,
	Fn<bool()> paused,
	const style::EmojiPan &st)
: Inner(parent, st, show, std::move(paused))
, _impl(std::make_unique<Impl>(this, std::move(show))) {
	setMouseTracking(true);
	_impl->ensureControls();
	GifSettingsChanged() | rpl::on_next([=] {
		_impl->syncUiState();
	}, lifetime());
	SavedGifsChangedStream().events() | rpl::on_next([=] {
		if (_impl->isShowingSaved()) {
			_impl->loadSavedGifs();
		} else if (_impl->activeSearch.isEmpty() && !ListSavedGifFiles().isEmpty()) {
			_impl->category = GifCategory::Saved;
			_impl->syncUiState();
			_impl->reloadCurrent();
		} else {
			_impl->syncUiState();
		}
	}, lifetime());
	_impl->syncUiState();
}

GifPickerWidget::~GifPickerWidget() = default;

void GifPickerWidget::setTargetPeer(PeerData *peer) {
	_impl->targetPeer = peer;
	const auto gen = AccountGeneration();
	if (_impl->accountGen != gen) {
		_impl->accountGen = gen;
		if (_impl->isShowingSaved()) {
			_impl->loadSavedGifs();
		} else {
			_impl->syncUiState();
		}
	}
}

rpl::producer<> GifPickerWidget::cancelRequests() const {
	return _impl->cancelStream.events();
}

void GifPickerWidget::refreshRecent() {
	_impl->syncUiState();
}

void GifPickerWidget::clearSelection() {
	if (_impl->hoveredIndex != -1) {
		_impl->hoveredIndex = -1;
		update();
	}
}

void GifPickerWidget::afterShown() {
	_impl->shown = true;
	_impl->setMoviesPaused(false);
	if (_impl->activeSearch.isEmpty()
		&& !ListSavedGifFiles().isEmpty()
		&& _impl->category != GifCategory::Saved) {
		_impl->selectCategory(GifCategory::Saved);
		return;
	}
	_impl->syncUiState();
	if (_impl->isReadyToLoad()) {
		if (_impl->tiles.empty() && !_impl->loadingPage && _impl->errorMessage.isEmpty()) {
			_impl->reloadCurrent();
		} else {
			_impl->startVisiblePreviews();
		}
	}
}

void GifPickerWidget::beforeHiding() {
	_impl->shown = false;
	_impl->setMoviesPaused(true);
}

object_ptr<ChatHelpers::TabbedSelector::InnerFooter> GifPickerWidget::createFooter() {
	auto footer = object_ptr<GifCategoryFooter>(
		this,
		st(),
		[=](GifCategory category) {
			_impl->selectCategory(category);
		});
	_impl->footer = footer.data();
	_impl->footer->setVisible(_impl->isReadyToLoad());
	return footer;
}

ChatHelpers::TabbedSelector::InnerFooter *GifPickerWidget::getFooter() const {
	return _impl->footer;
}

void GifPickerWidget::processHideFinished() {
	_impl->shown = false;
	_impl->setMoviesPaused(true);
}

void GifPickerWidget::processPanelHideFinished() {
	_impl->shown = false;
	_impl->setMoviesPaused(true);
}

int GifPickerWidget::countDesiredHeight(int newWidth) {
	if (newWidth > 0 && newWidth != _impl->layoutWidth) {
		_impl->relayout(newWidth);
	}
	return _impl->contentHeight;
}

void GifPickerWidget::visibleTopBottomUpdated(int visibleTop, int visibleBottom) {
	Inner::visibleTopBottomUpdated(visibleTop, visibleBottom);
	_impl->startVisiblePreviews();
	_impl->checkLoadMore();
}

void GifPickerWidget::paintEvent(QPaintEvent *e) {
	QPainter p(this);
	p.fillRect(e->rect(), st().bg);

	const auto w = width();
	if (!_impl->isReadyToLoad()) {
		const auto centerY = height() / 2;
		auto hq = PainterHighQualityEnabler(p);

		// Rounded "GIF" badge
		const auto badge = QRect((w - 48) / 2, centerY - 82, 48, 32);
		p.setPen(QPen(st::windowSubTextFg->c, 2));
		p.setBrush(Qt::NoBrush);
		p.drawRoundedRect(badge, 8, 8);
		p.setFont(st::semiboldFont);
		p.setPen(st::windowSubTextFg);
		p.drawText(badge, Qt::AlignCenter, u"GIF"_q);

		// Title
		p.setFont(st::semiboldFont);
		p.setPen(st::windowFg);
		const auto title = HasKlipyApiKey()
			? u"Search GIFs Online?"_q
			: u"KLIPY API Key Required"_q;
		p.drawText(QRect(24, centerY - 40, w - 48, 24), Qt::AlignCenter, title);

		// Description
		p.setFont(st::normalFont);
		p.setPen(st::windowSubTextFg);
		const auto desc = HasKlipyApiKey()
			? u"Searches and previews are sent to KLIPY only while this tab is open. No account ID or analytics are sent."_q
			: u"Add your KLIPY API key in Advanced Settings to search and send GIFs."_q;
		p.drawText(
			QRect(24, centerY - 12, w - 48, 48),
			Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap,
			desc);
		return;
	}

	// Section header
	p.setFont(st::semiboldFont);
	p.setPen(st::windowSubTextFg);
	p.drawText(
		QRect(kSidePad, _impl->searchTopHeight(), w - 2 * kSidePad, kHeaderHeight),
		Qt::AlignVCenter | Qt::AlignLeft,
		_impl->sectionTitle());

	if (_impl->tiles.empty()) {
		p.setFont(st::normalFont);
		p.setPen(st::windowSubTextFg);
		const auto msg = _impl->loadingPage
			? u"Loading GIFs..."_q
			: !_impl->errorMessage.isEmpty()
			? _impl->errorMessage
			: _impl->isShowingSaved()
			? u"No saved GIFs yet.\nRight-click a GIF in chat and choose Save to GIFs."_q
			: !_impl->activeSearch.isEmpty()
			? u"No results found for \"%1\""_q.arg(_impl->activeSearch)
			: u"No GIFs found."_q;
		p.drawText(
			QRect(24, (height() / 2) - 24, w - 48, 48),
			Qt::AlignCenter | Qt::TextWordWrap,
			msg);
		return;
	}

	auto hq = PainterHighQualityEnabler(p);
	const auto clip = e->rect();
	for (auto i = 0; i < int(_impl->tiles.size()); ++i) {
		const auto &tile = *_impl->tiles[i];
		if (!tile.rect.intersects(clip)) {
			continue;
		}
		QPainterPath path;
		path.addRoundedRect(tile.rect, kTileRadius, kTileRadius);
		p.save();
		p.setClipPath(path);
		p.fillRect(tile.rect, st::windowBgOver);
		if (tile.clip && tile.clip->started()) {
			const auto frame = tile.clip->current({
				.frame = tile.rect.size(),
				.outer = tile.rect.size(),
			}, crl::now());
			if (!frame.isNull()) {
				p.drawImage(tile.rect, frame);
			}
		} else if (!tile.currentFrame.isNull()) {
			p.drawImage(tile.rect, tile.currentFrame);
		}
		if (i == _impl->hoveredIndex) {
			p.setPen(QPen(st::windowBgActive->c, 2));
			p.setBrush(Qt::NoBrush);
			p.drawRoundedRect(tile.rect.adjusted(1, 1, -1, -1), kTileRadius, kTileRadius);
		}
		p.restore();
	}

	// Attribution footer inside scroll area
	if (!_impl->isShowingSaved()) {
		p.setFont(st::normalFont);
		p.setPen(st::windowSubTextFg);
		p.drawText(
			QRect(kSidePad, height() - 24, w - 2 * kSidePad, 20),
			Qt::AlignCenter,
			u"Powered by KLIPY"_q);
	}
}

void GifPickerWidget::mouseMoveEvent(QMouseEvent *e) {
	const auto idx = _impl->tileAt(e->pos());
	if (_impl->hoveredIndex != idx) {
		const auto old = _impl->hoveredIndex;
		_impl->hoveredIndex = idx;
		setCursor(idx >= 0 ? style::cur_pointer : style::cur_default);
		if (old >= 0 && old < int(_impl->tiles.size())) {
			update(_impl->tiles[old]->rect);
		}
		if (idx >= 0 && idx < int(_impl->tiles.size())) {
			update(_impl->tiles[idx]->rect);
		}
	}
}

void GifPickerWidget::leaveEventHook(QEvent *e) {
	if (_impl->hoveredIndex != -1) {
		const auto old = _impl->hoveredIndex;
		_impl->hoveredIndex = -1;
		setCursor(style::cur_default);
		if (old >= 0 && old < int(_impl->tiles.size())) {
			update(_impl->tiles[old]->rect);
		}
	}
}

void GifPickerWidget::mousePressEvent(QMouseEvent *e) {
	if (e->button() == Qt::LeftButton) {
		_impl->pressedIndex = _impl->tileAt(e->pos());
	}
}

void GifPickerWidget::mouseReleaseEvent(QMouseEvent *e) {
	if (e->button() == Qt::LeftButton && _impl->pressedIndex >= 0) {
		const auto idx = _impl->tileAt(e->pos());
		const auto pressed = base::take(_impl->pressedIndex);
		if (idx == pressed) {
			_impl->sendTile(idx);
		}
	}
}

void GifPickerWidget::contextMenuEvent(QContextMenuEvent *e) {
	const auto idx = _impl->tileAt(e->pos());
	if (idx < 0 || idx >= int(_impl->tiles.size())) {
		return;
	}
	const auto localPath = _impl->tiles[idx]->localPath;
	if (localPath.isEmpty()) {
		return;
	}
	_impl->menu = base::make_unique_q<Ui::PopupMenu>(this, st::popupMenuWithIcons);
	_impl->menu->addAction(u"Send GIF"_q, [=] {
		_impl->sendTile(idx);
	}, &st::menuIconGif);
	_impl->menu->addSeparator();
	_impl->menu->addAction(u"Remove from Saved GIFs"_q, [=] {
		QFile::remove(localPath);
		SavedGifsChangedStream().fire({});
	}, &st::menuIconDelete);
	_impl->menu->popup(e->globalPos());
	e->accept();
}

void SaveGifToLibrary(
		std::shared_ptr<Ui::Show> show,
		not_null<DocumentData*> document) {
	const auto srcPath = document->filepath(true);
	if (srcPath.isEmpty() || !QFileInfo::exists(srcPath)) {
		if (show) {
			show->showToast(u"GIF file is not available locally yet."_q);
		}
		return;
	}
	const auto dirPath = SavedGifsDir();
	if (dirPath.isEmpty()) {
		if (show) {
			show->showToast(u"Could not access saved GIFs folder."_q);
		}
		return;
	}
	QDir().mkpath(dirPath);

	const QFileInfo srcInfo(srcPath);
	const auto srcSize = srcInfo.size();
	if (srcSize <= 0) {
		if (show) {
			show->showToast(u"GIF file is empty."_q);
		}
		return;
	}

	QByteArray srcHash;
	for (const auto &fi : ListSavedGifFiles()) {
		if (fi.size() != srcSize) {
			continue;
		}
		if (srcHash.isEmpty()) {
			srcHash = GifFileSha256(srcPath);
		}
		if (!srcHash.isEmpty() && GifFileSha256(fi.absoluteFilePath()) == srcHash) {
			if (show) {
				show->showToast(u"Already in your GIFs."_q);
			}
			return;
		}
	}

	auto ext = srcInfo.suffix().toLower();
	if (ext != u"gif"_q && ext != u"webp"_q && ext != u"mp4"_q && ext != u"webm"_q) {
		ext = u"gif"_q;
	}
	auto stem = srcInfo.completeBaseName();
	if (stem.isEmpty()) {
		stem = u"gif"_q;
	}
	auto dest = dirPath + '/' + stem + '.' + ext;
	auto n = 2;
	while (QFileInfo::exists(dest)) {
		dest = dirPath + '/' + stem + '_' + QString::number(n++) + '.' + ext;
	}
	if (!QFile::copy(srcPath, dest)) {
		if (show) {
			show->showToast(u"Could not save GIF."_q);
		}
		return;
	}
	SavedGifsChangedStream().fire({});
	if (show) {
		show->showToast(u"Added to GIFs."_q);
	}
}

} // namespace Delta
