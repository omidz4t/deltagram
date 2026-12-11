/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#include "delta/delta_stickers.h"

#include "delta/delta_bridge.h"

#include "chat_helpers/compose/compose_show.h"
#include "chat_helpers/tabbed_selector.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_file_origin.h"
#include "data/data_peer.h"
#include "lang/lang_keys.h"
#include "lottie/lottie_single_player.h"
#include "media/clip/media_clip_reader.h"
#include "main/main_session.h"
#include "styles/palette.h"
#include "styles/style_boxes.h"
#include "styles/style_chat_helpers.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"
#include "ui/controls/tabbed_search.h"
#include "ui/layers/generic_box.h"
#include "ui/layers/show.h"
#include "ui/painter.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/vertical_layout.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QSaveFile>
#include <QtGui/QImageReader>
#include <QtGui/QMovie>
#include <QtGui/QPixmap>
#include <QtWidgets/QFileDialog>

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace Delta {
namespace {

constexpr auto kColumns = 5;
constexpr auto kGridMargin = 8;
constexpr auto kHeaderHeight = 30;
constexpr auto kFooterHeight = 40;
constexpr auto kMaxRecent = 20;
constexpr auto kMaxStaticStickerSide = 300;
constexpr auto kMaxStickerBytes = 1024 * 1024; // 1 MiB

struct BuiltInSpec {
	const char *dir;
	const char *title;
};

constexpr BuiltInSpec kBuiltInPacks[] = {
	{ "emoticons", "Emoticons" },
	{ "clothes", "Clothes" },
	{ "animals", "Animals" },
	{ "food", "Food" },
	{ "weather", "Weather" },
};

[[nodiscard]] bool IsStickerExtension(const QString &path) {
	const auto ext = QFileInfo(path).suffix().toLower();
	return (ext == u"png"_q)
		|| (ext == u"webp"_q)
		|| (ext == u"gif"_q)
		|| (ext == u"tgs"_q)
		|| (ext == u"webm"_q);
}

[[nodiscard]] bool IsTgsFile(const QString &path) {
	return QFileInfo(path).suffix().compare(u"tgs"_q, Qt::CaseInsensitive) == 0;
}

[[nodiscard]] bool IsGifFile(const QString &path) {
	return QFileInfo(path).suffix().compare(u"gif"_q, Qt::CaseInsensitive) == 0;
}

[[nodiscard]] bool IsVideoStickerFile(const QString &path) {
	const auto ext = QFileInfo(path).suffix().toLower();
	return (ext == u"webm"_q) || (ext == u"mp4"_q);
}

[[nodiscard]] bool IsPlainPackName(const QString &name) {
	const auto trimmed = name.trimmed();
	if (trimmed.isEmpty() || trimmed == u"."_q || trimmed == u".."_q) {
		return false;
	}
	if (trimmed.startsWith('.')) {
		return false;
	}
	return !trimmed.contains('/') && !trimmed.contains('\\');
}

[[nodiscard]] QString ResolveBuiltInStickersDir() {
	const auto appDir = QCoreApplication::applicationDirPath();
	const QStringList candidates = {
		appDir + u"/built-in-stickers"_q,
		appDir + u"/../built-in-stickers"_q,
		appDir + u"/../Resources/built-in-stickers"_q,
		appDir + u"/../share/deltagram/built-in-stickers"_q,
		QDir::currentPath() + u"/assets/built-in-stickers"_q,
	};
	for (const auto &candidate : candidates) {
		if (QDir(candidate).exists()) {
			return candidate;
		}
	}
	return QString();
}

struct StickerEntry {
	QString path;
	QString packDir;
	QString fileName;
	bool isBuiltIn = false;
};

struct StickerPack {
	QString name;
	QString dirName;
	bool isBuiltIn = false;
	bool isRecent = false;
	std::vector<StickerEntry> stickers;
};

[[nodiscard]] QString RecentFilePath() {
	const auto dir = CurrentAccountStickersDir();
	return dir.isEmpty() ? QString() : (dir + u"/.recent.json"_q);
}

[[nodiscard]] std::vector<StickerEntry> LoadRecentEntries(
		const QString &ownRoot,
		const QString &builtInRoot) {
	std::vector<StickerEntry> out;
	const auto filePath = RecentFilePath();
	if (filePath.isEmpty()) {
		return out;
	}
	QFile f(filePath);
	if (!f.open(QIODevice::ReadOnly)) {
		return out;
	}
	const auto doc = QJsonDocument::fromJson(f.readAll());
	if (!doc.isArray()) {
		return out;
	}
	for (const auto &val : doc.array()) {
		const auto obj = val.toObject();
		const auto pack = obj.value(u"pack"_q).toString();
		const auto file = obj.value(u"file"_q).toString();
		const auto isBuiltIn = obj.value(u"is_built_in"_q).toBool();
		const auto root = isBuiltIn ? builtInRoot : ownRoot;
		if (root.isEmpty() || pack.isEmpty() || file.isEmpty()) {
			continue;
		}
		const auto full = root + '/' + pack + '/' + file;
		if (QFileInfo::exists(full) && IsStickerExtension(full)) {
			out.push_back(StickerEntry{
				.path = full,
				.packDir = pack,
				.fileName = file,
				.isBuiltIn = isBuiltIn,
			});
		}
	}
	return out;
}

void RecordRecentSticker(const StickerEntry &entry) {
	const auto filePath = RecentFilePath();
	if (filePath.isEmpty()) {
		return;
	}
	QJsonArray arr;
	QJsonObject first;
	first.insert(u"pack"_q, entry.packDir);
	first.insert(u"file"_q, entry.fileName);
	first.insert(u"is_built_in"_q, entry.isBuiltIn);
	arr.push_back(first);

	QFile existing(filePath);
	if (existing.open(QIODevice::ReadOnly)) {
		const auto doc = QJsonDocument::fromJson(existing.readAll());
		if (doc.isArray()) {
			for (const auto &val : doc.array()) {
				if (arr.size() >= kMaxRecent) {
					break;
				}
				const auto obj = val.toObject();
				if (obj.value(u"pack"_q).toString() == entry.packDir
					&& obj.value(u"file"_q).toString() == entry.fileName
					&& obj.value(u"is_built_in"_q).toBool() == entry.isBuiltIn) {
					continue;
				}
				arr.push_back(obj);
			}
		}
	}
	QDir().mkpath(QFileInfo(filePath).absolutePath());
	QSaveFile out(filePath);
	if (out.open(QIODevice::WriteOnly)) {
		out.write(QJsonDocument(arr).toJson(QJsonDocument::Compact));
		out.commit();
	}
}

[[nodiscard]] std::vector<StickerPack> LoadAllPacks() {
	std::vector<StickerPack> packs;
	const auto ownRoot = CurrentAccountStickersDir();
	const auto builtInRoot = ResolveBuiltInStickersDir();

	// 1. Recent stickers
	auto recent = LoadRecentEntries(ownRoot, builtInRoot);
	if (!recent.empty()) {
		packs.push_back(StickerPack{
			.name = u"Recent"_q,
			.dirName = QString(),
			.isBuiltIn = false,
			.isRecent = true,
			.stickers = std::move(recent),
		});
	}

	// 2. Account's own collections (sorted by name, stickers newest first)
	if (!ownRoot.isEmpty()) {
		QDir rootDir(ownRoot);
		rootDir.mkpath(u"."_q);
		auto dirs = rootDir.entryInfoList(
			QDir::Dirs | QDir::NoDotAndDotDot,
			QDir::Name | QDir::IgnoreCase);
		for (const auto &dirInfo : dirs) {
			const auto packName = dirInfo.fileName();
			if (!IsPlainPackName(packName)) {
				continue;
			}
			StickerPack pack;
			pack.name = packName;
			pack.dirName = packName;
			pack.isBuiltIn = false;
			QDir packDir(dirInfo.absoluteFilePath());
			auto files = packDir.entryInfoList(
				QDir::Files,
				QDir::Time); // newest first
			for (const auto &fi : files) {
				if (!IsStickerExtension(fi.absoluteFilePath())) {
					continue;
				}
				pack.stickers.push_back(StickerEntry{
					.path = fi.absoluteFilePath(),
					.packDir = packName,
					.fileName = fi.fileName(),
					.isBuiltIn = false,
				});
			}
			packs.push_back(std::move(pack));
		}
	}

	// 3. Built-in sticker packs
	if (!builtInRoot.isEmpty()) {
		for (const auto &spec : kBuiltInPacks) {
			const auto dirName = QString::fromLatin1(spec.dir);
			QDir packDir(builtInRoot + '/' + dirName);
			if (!packDir.exists()) {
				continue;
			}
			StickerPack pack;
			pack.name = QString::fromLatin1(spec.title);
			pack.dirName = dirName;
			pack.isBuiltIn = true;
			auto files = packDir.entryInfoList(
				QDir::Files,
				QDir::Name | QDir::IgnoreCase);
			for (const auto &fi : files) {
				if (!IsStickerExtension(fi.absoluteFilePath())) {
					continue;
				}
				pack.stickers.push_back(StickerEntry{
					.path = fi.absoluteFilePath(),
					.packDir = dirName,
					.fileName = fi.fileName(),
					.isBuiltIn = true,
				});
			}
			if (!pack.stickers.empty()) {
				packs.push_back(std::move(pack));
			}
		}
	}

	return packs;
}

[[nodiscard]] QString UniqueTargetPath(
		const QString &packDir,
		const QString &stem,
		const QString &ext) {
	const auto cleanStem = stem.isEmpty() ? u"sticker"_q : stem;
	auto candidate = packDir + '/' + cleanStem + '.' + ext;
	auto idx = 2;
	while (QFileInfo::exists(candidate)) {
		candidate = packDir + '/' + cleanStem + '_' + QString::number(idx++) + '.' + ext;
	}
	return candidate;
}

[[nodiscard]] rpl::event_stream<> &StickersChangedStream() {
	static rpl::event_stream<> stream;
	return stream;
}

[[nodiscard]] QByteArray FileSha256(const QString &path) {
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly)) {
		return {};
	}
	QCryptographicHash hash(QCryptographicHash::Sha256);
	hash.addData(&f);
	return hash.result();
}

[[nodiscard]] bool IsFileAlreadyInPack(
		const QString &sourcePath,
		const QString &packDir) {
	const QFileInfo srcInfo(sourcePath);
	const auto srcSize = srcInfo.size();
	if (srcSize <= 0 || !QDir(packDir).exists()) {
		return false;
	}
	QByteArray srcHash;
	const auto files = QDir(packDir).entryInfoList(QDir::Files);
	for (const auto &fi : files) {
		if (fi.size() != srcSize) {
			continue;
		}
		if (srcHash.isEmpty()) {
			srcHash = FileSha256(sourcePath);
			if (srcHash.isEmpty()) {
				return false;
			}
		}
		if (FileSha256(fi.absoluteFilePath()) == srcHash) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] bool ImportStickerFileToPack(
		const QString &sourcePath,
		const QString &packName,
		QString *errorOut = nullptr,
		bool *alreadyExistsOut = nullptr) {
	if (alreadyExistsOut) {
		*alreadyExistsOut = false;
	}
	const auto ownRoot = CurrentAccountStickersDir();
	if (ownRoot.isEmpty() || !IsPlainPackName(packName)) {
		if (errorOut) *errorOut = u"Invalid sticker pack name."_q;
		return false;
	}
	const auto packDir = ownRoot + '/' + packName;
	QDir().mkpath(packDir);

	if (IsFileAlreadyInPack(sourcePath, packDir)) {
		if (alreadyExistsOut) {
			*alreadyExistsOut = true;
		}
		return true;
	}

	const QFileInfo fi(sourcePath);
	const auto ext = fi.suffix().toLower();
	const auto stem = fi.completeBaseName();

	// Keep .tgs (Telegram Lottie), .webm (video sticker), and animated .gif/.webp intact.
	if (ext == u"tgs"_q || ext == u"webm"_q || ext == u"gif"_q || ext == u"webp"_q) {
		if (fi.size() <= 0) {
			if (errorOut) *errorOut = u"Sticker file is empty."_q;
			return false;
		}
		if (fi.size() > kMaxStickerBytes && ext != u"tgs"_q) {
			if (errorOut) *errorOut = u"Animated sticker exceeds 1 MiB limit."_q;
			return false;
		}
		const auto dest = UniqueTargetPath(packDir, stem, ext);
		if (!QFile::copy(sourcePath, dest)) {
			if (errorOut) *errorOut = u"Could not copy sticker file."_q;
			return false;
		}
		return true;
	}

	// Static images: scale down to max 300px per side as PNG.
	QImageReader reader(sourcePath);
	reader.setAutoTransform(true);
	auto img = reader.read();
	if (img.isNull()) {
		if (errorOut) *errorOut = u"Could not decode image file."_q;
		return false;
	}
	if (img.width() > kMaxStaticStickerSide || img.height() > kMaxStaticStickerSide) {
		img = img.scaled(
			kMaxStaticStickerSide,
			kMaxStaticStickerSide,
			Qt::KeepAspectRatio,
			Qt::SmoothTransformation);
	}
	const auto dest = UniqueTargetPath(packDir, stem, u"png"_q);
	if (!img.save(dest, "PNG")) {
		if (errorOut) *errorOut = u"Could not save PNG sticker."_q;
		return false;
	}
	return true;
}

class StickerPackFooter final : public ChatHelpers::TabbedSelector::InnerFooter {
public:
	StickerPackFooter(
		QWidget *parent,
		const style::EmojiPan &st,
		Fn<void(int)> onSelectPack,
		Fn<void()> onManage)
	: InnerFooter(parent, st)
	, _onSelectPack(std::move(onSelectPack))
	, _onManage(std::move(onManage)) {
		setMouseTracking(true);
		resize(width(), kFooterHeight);
	}

	struct IconItem {
		QString title;
		QString samplePath;
		bool isRecent = false;
		QPixmap thumb;
	};

	void setPacks(const std::vector<StickerPack> &packs) {
		_items.clear();
		_items.reserve(packs.size());
		for (const auto &p : packs) {
			IconItem item;
			item.title = p.name;
			item.isRecent = p.isRecent;
			if (!p.stickers.empty()) {
				item.samplePath = p.stickers.front().path;
				if (!IsTgsFile(item.samplePath)) {
					QImageReader reader(item.samplePath);
					reader.setAutoTransform(true);
					const auto img = reader.read();
					if (!img.isNull()) {
						const auto dpr = style::DevicePixelRatio();
						const auto sz = 24 * dpr;
						auto scaled = img.scaled(
							sz, sz, Qt::KeepAspectRatio, Qt::SmoothTransformation);
						scaled.setDevicePixelRatio(dpr);
						item.thumb = QPixmap::fromImage(std::move(scaled));
					}
				}
			}
			_items.push_back(std::move(item));
		}
		if (_active >= int(_items.size())) {
			_active = 0;
		}
		update();
	}

	void setActiveIndex(int index) {
		if (_active != index) {
			_active = index;
			update();
		}
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.fillRect(rect(), st().categoriesBg);
		auto hq = PainterHighQualityEnabler(p);

		const auto totalSlots = int(_items.size()) + 1; // +1 for "+" manage button
		if (totalSlots <= 0 || width() <= 0) {
			return;
		}
		const auto slotW = std::min(40, std::max(28, width() / totalSlots));
		const auto totalW = slotW * totalSlots;
		const auto startX = std::max(4, (width() - totalW) / 2);

		for (auto i = 0; i < totalSlots; ++i) {
			const auto cell = QRect(startX + i * slotW, 0, slotW, height());
			const auto cx = cell.x() + cell.width() * 0.5;
			const auto cy = cell.y() + cell.height() * 0.5;
			const auto isManage = (i == int(_items.size()));
			const auto isActive = !isManage && (_active == i);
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
			if (isManage) {
				const auto &icon = st::settingsIconAdd;
				icon.paint(
					p,
					int(std::round(cx - icon.width() * 0.5)),
					int(std::round(cy - icon.height() * 0.5)),
					width(),
					st::windowSubTextFg->c);
			} else {
				const auto &item = _items[i];
				if (item.isRecent) {
					const auto &icon = st::menuIconSchedule;
					icon.paint(
						p,
						int(std::round(cx - icon.width() * 0.5)),
						int(std::round(cy - icon.height() * 0.5)),
						width(),
						isActive ? st::windowActiveTextFg->c : st::windowSubTextFg->c);
				} else if (!item.thumb.isNull()) {
					const auto sz = item.thumb.deviceIndependentSize();
					p.drawPixmap(
						int(std::round(cx - sz.width() * 0.5)),
						int(std::round(cy - sz.height() * 0.5)),
						item.thumb);
				} else {
					p.setFont(st::semiboldFont);
					p.setPen(isActive ? st::windowActiveTextFg : st::windowSubTextFg);
					const auto ch = item.title.isEmpty()
						? u"★"_q
						: item.title.left(1).toUpper();
					p.drawText(cell, Qt::AlignCenter, ch);
				}
			}
		}
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		const auto idx = indexAt(e->pos());
		if (_hovered != idx) {
			_hovered = idx;
			setCursor(idx >= 0 ? style::cur_pointer : style::cur_default);
			update();
		}
	}

	void leaveEventHook(QEvent *) override {
		if (_hovered != -1) {
			_hovered = -1;
			update();
		}
	}

	void mousePressEvent(QMouseEvent *e) override {
		if (e->button() != Qt::LeftButton) {
			return;
		}
		const auto idx = indexAt(e->pos());
		if (idx == int(_items.size())) {
			if (_onManage) _onManage();
		} else if (idx >= 0 && idx < int(_items.size())) {
			_active = idx;
			update();
			if (_onSelectPack) _onSelectPack(idx);
		}
	}

private:
	[[nodiscard]] int indexAt(QPoint pos) const {
		const auto totalSlots = int(_items.size()) + 1;
		if (totalSlots <= 0 || width() <= 0) {
			return -1;
		}
		const auto slotW = std::min(40, std::max(28, width() / totalSlots));
		const auto totalW = slotW * totalSlots;
		const auto startX = std::max(4, (width() - totalW) / 2);
		if (pos.x() < startX || pos.x() >= startX + totalW) {
			return -1;
		}
		return (pos.x() - startX) / slotW;
	}

	std::vector<IconItem> _items;
	Fn<void(int)> _onSelectPack;
	Fn<void()> _onManage;
	int _active = 0;
	int _hovered = -1;

};

struct StickerCell {
	StickerEntry entry;
	QRect rect;
	int packIndex = 0;
};

struct SectionHeaderLayout {
	int packIndex = 0;
	QString title;
	bool isUserPack = false;
	QRect rect;
	QRect addBtnRect;
};

struct AnimatedSlot {
	std::unique_ptr<Lottie::SinglePlayer> lottie;
	std::unique_ptr<QMovie> movie;
	Media::Clip::ReaderPointer clip;
	QSize clipSize;
	rpl::lifetime lifetime;
};

} // namespace

struct StickerPickerWidget::Impl {
	StickerPickerWidget *owner = nullptr;
	std::shared_ptr<ChatHelpers::Show> show;
	Fn<bool()> paused;
	PeerData *targetPeer = nullptr;
	QPointer<StickerPackFooter> footer;
	std::unique_ptr<Ui::TabbedSearch> search;
	rpl::event_stream<> cancelRequests;
	base::unique_qptr<Ui::PopupMenu> menu;

	std::vector<StickerPack> allPacks;
	std::vector<StickerPack> visiblePacks;
	std::vector<SectionHeaderLayout> headers;
	std::vector<StickerCell> cells;

	std::unordered_map<QString, QPixmap> pixmapCache;
	std::unordered_map<QString, std::unique_ptr<AnimatedSlot>> animCache;

	QString query;
	int accountGen = -1;
	int layoutWidth = 0;
	int contentHeight = 260;
	int hoveredCell = -1;
	int pressedCell = -1;
	int hoveredAddHeader = -1;
	int visibleTop = 0;
	int visibleBottom = 600;
	bool shown = false;

	void reloadPacks() {
		accountGen = AccountGeneration();
		allPacks = LoadAllPacks();
		applyFilter();
	}

	void applyFilter() {
		visiblePacks.clear();
		const auto q = query.trimmed().toLower();
		if (q.isEmpty()) {
			visiblePacks = allPacks;
		} else {
			for (const auto &pack : allPacks) {
				if (pack.isRecent) {
					continue;
				}
				const auto packMatches = pack.name.toLower().contains(q);
				StickerPack filtered;
				filtered.name = pack.name;
				filtered.dirName = pack.dirName;
				filtered.isBuiltIn = pack.isBuiltIn;
				for (const auto &s : pack.stickers) {
					if (packMatches || s.fileName.toLower().contains(q)) {
						filtered.stickers.push_back(s);
					}
				}
				if (!filtered.stickers.empty()) {
					visiblePacks.push_back(std::move(filtered));
				}
			}
		}
		if (footer) {
			footer->setPacks(visiblePacks);
		}
		relayout(layoutWidth > 0 ? layoutWidth : std::max(owner->width(), 320));
		owner->resize(
			owner->width(),
			std::max(contentHeight, owner->minimalHeight()));
		owner->update();
	}

	void relayout(int width) {
		layoutWidth = std::max(width, 160);
		headers.clear();
		cells.clear();

		const auto searchH = search ? search->height() : 0;
		auto y = searchH + 4;
		const auto innerW = std::max(80, layoutWidth - kGridMargin * 2);
		const auto cellSize = std::max(44, innerW / kColumns);

		for (auto pIdx = 0; pIdx < int(visiblePacks.size()); ++pIdx) {
			const auto &pack = visiblePacks[pIdx];
			SectionHeaderLayout hdr;
			hdr.packIndex = pIdx;
			hdr.title = pack.name;
			hdr.isUserPack = (!pack.isBuiltIn && !pack.isRecent);
			hdr.rect = QRect(kGridMargin, y, innerW, kHeaderHeight);
			if (hdr.isUserPack) {
				hdr.addBtnRect = QRect(
					layoutWidth - kGridMargin - 28,
					y + 2,
					26,
					26);
			}
			headers.push_back(std::move(hdr));
			y += kHeaderHeight;

			if (pack.stickers.empty()) {
				y += 28;
				continue;
			}
			auto col = 0;
			for (const auto &s : pack.stickers) {
				const auto x = kGridMargin + col * cellSize;
				cells.push_back(StickerCell{
					.entry = s,
					.rect = QRect(x, y, cellSize, cellSize),
					.packIndex = pIdx,
				});
				if (++col >= kColumns) {
					col = 0;
					y += cellSize;
				}
			}
			if (col > 0) {
				y += cellSize;
			}
			y += 6;
		}
		contentHeight = std::max({
			y + 12,
			searchH + 220,
			owner ? owner->minimalHeight() : 0,
		});
	}

	const QPixmap &staticPixmapFor(const QString &path, int targetPx) {
		auto it = pixmapCache.find(path);
		if (it != pixmapCache.end()) {
			return it->second;
		}
		QPixmap pm;
		QImageReader reader(path);
		reader.setAutoTransform(true);
		const auto img = reader.read();
		if (!img.isNull()) {
			const auto dpr = style::DevicePixelRatio();
			const auto sz = targetPx * dpr;
			auto scaled = img.scaled(
				sz, sz, Qt::KeepAspectRatio, Qt::SmoothTransformation);
			scaled.setDevicePixelRatio(dpr);
			pm = QPixmap::fromImage(std::move(scaled));
		}
		return pixmapCache.emplace(path, std::move(pm)).first->second;
	}

	AnimatedSlot *animatedFor(const QString &path, int targetPx) {
		auto it = animCache.find(path);
		if (it != animCache.end()) {
			return it->second.get();
		}
		auto slot = std::make_unique<AnimatedSlot>();
		const auto weakOwner = QPointer<StickerPickerWidget>(owner);
		if (IsTgsFile(path)) {
			const auto dpr = style::DevicePixelRatio();
			const auto box = QSize(targetPx, targetPx) * dpr;
			slot->lottie = std::make_unique<Lottie::SinglePlayer>(
				Lottie::ReadContent(QByteArray(), path),
				Lottie::FrameRequest{ box });
			slot->lottie->updates(
			) | rpl::on_next([=] {
				if (weakOwner && weakOwner->_impl->shown) {
					weakOwner->update();
				}
			}, slot->lifetime);
		} else if (IsGifFile(path)) {
			slot->movie = std::make_unique<QMovie>(path);
			slot->movie->setCacheMode(QMovie::CacheAll);
			QObject::connect(slot->movie.get(), &QMovie::frameChanged, owner, [=] {
				if (weakOwner && weakOwner->_impl->shown) {
					weakOwner->update();
				}
			});
			if (shown && (!paused || !paused())) {
				slot->movie->start();
			}
		} else if (IsVideoStickerFile(path)) {
			const auto rawSlot = slot.get();
			slot->clip = Media::Clip::MakeReader(
				path,
				[=](Media::Clip::Notification update) {
					if (!weakOwner || !rawSlot->clip) {
						return;
					}
					if (update == Media::Clip::Notification::Reinit) {
						if (rawSlot->clip->state() == Media::Clip::State::Error) {
							rawSlot->clip.setBad();
							return;
						}
						if (rawSlot->clip->ready() && !rawSlot->clip->started()) {
							const auto w = rawSlot->clip->width();
							const auto h = rawSlot->clip->height();
							const auto sz = (w > 0 && h > 0)
								? QSize(w, h).scaled(targetPx, targetPx, Qt::KeepAspectRatio)
								: QSize(targetPx, targetPx);
							rawSlot->clipSize = sz;
							rawSlot->clip->start({
								.frame = sz,
								.outer = sz,
								.factor = style::DevicePixelRatio(),
								.keepAlpha = true,
							});
						}
					}
					if (weakOwner && weakOwner->_impl->shown) {
						weakOwner->update();
					}
				});
		}
		auto *raw = slot.get();
		animCache.emplace(path, std::move(slot));
		return raw;
	}

	void setAnimationsPaused(bool pause) {
		for (auto &[path, slot] : animCache) {
			if (slot->movie) {
				slot->movie->setPaused(pause);
				if (!pause && slot->movie->state() == QMovie::NotRunning) {
					slot->movie->start();
				}
			}
		}
	}

	void syncFooterActive() {
		if (!footer || headers.empty()) {
			return;
		}
		auto active = 0;
		for (const auto &h : headers) {
			if (h.rect.top() <= visibleTop + 40) {
				active = h.packIndex;
			}
		}
		footer->setActiveIndex(active);
	}

	void sendSticker(const StickerEntry &entry) {
		if (!targetPeer) {
			return;
		}
		RecordRecentSticker(entry);
		const auto weakOwner = QPointer<StickerPickerWidget>(owner);
		SendStickerFile(
			targetPeer,
			entry.path,
			entry.fileName,
			[=](QString error) {
				if (!error.isEmpty() && weakOwner && weakOwner->_impl->show) {
					weakOwner->_impl->show->showToast(error);
				}
			});
		reloadPacks();
		cancelRequests.fire({});
	}

	void importFilesIntoPack(const QString &packName) {
		const auto files = QFileDialog::getOpenFileNames(
			owner,
			u"Add Stickers to \"%1\""_q.arg(packName),
			QString(),
			u"Stickers (*.png *.webp *.gif *.tgs *.webm);;All Files (*)"_q);
		if (files.isEmpty()) {
			return;
		}
		auto added = 0;
		QString lastError;
		for (const auto &f : files) {
			if (ImportStickerFileToPack(f, packName, &lastError)) {
				++added;
			}
		}
		reloadPacks();
		if (show) {
			if (added > 0) {
				show->showToast(added == 1
					? u"Added 1 sticker to %1."_q.arg(packName)
					: u"Added %1 stickers to %2."_q.arg(added).arg(packName));
			} else if (!lastError.isEmpty()) {
				show->showToast(lastError);
			}
		}
	}

	void showManagePacksBox() {
		if (!show) {
			return;
		}
		const auto weakOwner = QPointer<StickerPickerWidget>(owner);
		show->showBox(Box([=](not_null<Ui::GenericBox*> box) {
			box->setTitle(rpl::single(u"Sticker Packs"_q));
			const auto side = st::boxRowPadding.left();
			const auto skip = st::defaultVerticalListSkip;
			const auto ownRoot = CurrentAccountStickersDir();

			const auto nameField = box->addRow(
				object_ptr<Ui::InputField>(
					box,
					st::defaultInputField,
					rpl::single(u"New pack name"_q)),
				style::margins(side, skip, side, skip));

			const auto createBtn = box->addRow(
				object_ptr<Ui::RoundButton>(
					box,
					rpl::single(u"Create Pack & Import Stickers (.tgs, .webp, .png, .gif)"_q),
					st::defaultActiveButton),
				style::margins(side, 0, side, skip * 2));
			createBtn->setFullWidth(0);

			const auto listWrap = box->addRow(
				object_ptr<Ui::VerticalLayout>(box),
				style::margins());

			const auto rebuildList = std::make_shared<Fn<void()>>();
			*rebuildList = [=] {
				while (listWrap->count() > 0) {
					delete listWrap->widgetAt(0);
				}
				if (ownRoot.isEmpty()) {
					return;
				}
				QDir rootDir(ownRoot);
				auto dirs = rootDir.entryInfoList(
					QDir::Dirs | QDir::NoDotAndDotDot,
					QDir::Name | QDir::IgnoreCase);
				if (!dirs.isEmpty()) {
					Ui::AddDivider(listWrap);
					Ui::AddSkip(listWrap);
					Ui::AddSubsectionTitle(listWrap, rpl::single(u"Your Packs"_q));
				}
				for (const auto &d : dirs) {
					const auto packName = d.fileName();
					if (!IsPlainPackName(packName)) {
						continue;
					}
					const auto row = listWrap->add(
						object_ptr<Ui::SettingsButton>(
							listWrap,
							rpl::single(packName),
							st::settingsButtonNoIcon));
					row->setClickedCallback([=] {
						if (weakOwner) {
							weakOwner->_impl->importFilesIntoPack(packName);
							(*rebuildList)();
						}
					});
					const auto rowMenu = row->lifetime().make_state<
						base::unique_qptr<Ui::PopupMenu>>();
					row->events(
					) | rpl::filter([](not_null<QEvent*> e) {
						return e->type() == QEvent::ContextMenu;
					}) | rpl::on_next([=](not_null<QEvent*> e) {
						*rowMenu = base::make_unique_q<Ui::PopupMenu>(
							row,
							st::popupMenuWithIcons);
						(*rowMenu)->addAction(u"Add Stickers…"_q, [=] {
							if (weakOwner) {
								weakOwner->_impl->importFilesIntoPack(packName);
								(*rebuildList)();
							}
						}, &st::menuIconAddToFolder);
						(*rowMenu)->addAction(u"Delete Pack"_q, [=] {
							QDir(ownRoot + '/' + packName).removeRecursively();
							if (weakOwner) {
								weakOwner->_impl->reloadPacks();
							}
							(*rebuildList)();
						}, &st::menuIconDelete);
						(*rowMenu)->popup(QCursor::pos());
						e->accept();
					}, row->lifetime());
				}
				listWrap->resizeToWidth(listWrap->width());
			};

			createBtn->setClickedCallback([=] {
				const auto name = nameField->getLastText().trimmed();
				if (!IsPlainPackName(name)) {
					nameField->showError();
					return;
				}
				if (ownRoot.isEmpty()) {
					return;
				}
				QDir().mkpath(ownRoot + '/' + name);
				nameField->setText(QString());
				if (weakOwner) {
					weakOwner->_impl->importFilesIntoPack(name);
				}
				(*rebuildList)();
			});

			(*rebuildList)();

			box->addRow(
				object_ptr<Ui::FlatLabel>(
					box,
					u"Supports Telegram animated Lottie (.tgs), WebP, PNG, and animated GIF stickers. Click a pack to add stickers, or right-click to delete."_q,
					st::boxDividerLabel),
				style::margins(side, skip, side, skip));

			box->addButton(tr::lng_close(), [=] { box->closeBox(); });
		}));
	}
};

StickerPickerWidget::StickerPickerWidget(
	QWidget *parent,
	std::shared_ptr<ChatHelpers::Show> show,
	Fn<bool()> paused,
	const style::EmojiPan &st)
: Inner(parent, st, show, std::move(paused))
, _impl(std::make_unique<Impl>()) {
	_impl->owner = this;
	_impl->show = show;
	_impl->paused = [=] { return false; };
	setMouseTracking(true);

	_impl->search = std::make_unique<Ui::TabbedSearch>(
		this,
		st,
		Ui::SearchDescriptor{
			.st = st.search,
			.groups = rpl::single(std::vector<Ui::EmojiGroup>()),
		});
	_impl->search->queryValue(
	) | rpl::skip(1) | rpl::on_next([=](std::vector<QString> &&parts) {
		QString joined;
		for (const auto &part : parts) {
			if (!part.isEmpty()) {
				if (!joined.isEmpty()) joined += QLatin1Char(' ');
				joined += part;
			}
		}
		_impl->query = std::move(joined);
		_impl->applyFilter();
	}, lifetime());

	StickersChangedStream().events() | rpl::on_next([=] {
		_impl->reloadPacks();
	}, lifetime());

	_impl->reloadPacks();
}

StickerPickerWidget::~StickerPickerWidget() = default;

void StickerPickerWidget::setTargetPeer(PeerData *peer) {
	_impl->targetPeer = peer;
	if (_impl->accountGen != AccountGeneration()) {
		_impl->reloadPacks();
	}
}

void StickerPickerWidget::refreshRecent() {
	StickersChangedStream().events() | rpl::on_next([=] {
		_impl->reloadPacks();
	}, lifetime());

	_impl->reloadPacks();
}

void StickerPickerWidget::clearSelection() {
	if (_impl->hoveredCell != -1 || _impl->pressedCell != -1) {
		_impl->hoveredCell = -1;
		_impl->pressedCell = -1;
		update();
	}
}

object_ptr<ChatHelpers::TabbedSelector::InnerFooter> StickerPickerWidget::createFooter() {
	auto footer = object_ptr<StickerPackFooter>(
		this,
		st(),
		[=](int packIndex) {
			for (const auto &h : _impl->headers) {
				if (h.packIndex == packIndex) {
					const auto searchH = _impl->search ? _impl->search->height() : 0;
					scrollTo(std::max(0, h.rect.top() - searchH));
					break;
				}
			}
		},
		[=] {
			_impl->showManagePacksBox();
		});
	_impl->footer = footer.data();
	_impl->footer->setPacks(_impl->visiblePacks);
	return footer;
}

ChatHelpers::TabbedSelector::InnerFooter *StickerPickerWidget::getFooter() const {
	return _impl->footer;
}

void StickerPickerWidget::afterShown() {
	_impl->shown = true;
	if (_impl->accountGen != AccountGeneration()) {
		_impl->reloadPacks();
	}
	_impl->setAnimationsPaused(false);
	update();
}

void StickerPickerWidget::beforeHiding() {
	_impl->shown = false;
	_impl->setAnimationsPaused(true);
}

void StickerPickerWidget::processHideFinished() {
	_impl->shown = false;
	_impl->setAnimationsPaused(true);
}

void StickerPickerWidget::processPanelHideFinished() {
	_impl->shown = false;
	_impl->setAnimationsPaused(true);
}

rpl::producer<> StickerPickerWidget::cancelRequests() const {
	return _impl->cancelRequests.events();
}

int StickerPickerWidget::countDesiredHeight(int newWidth) {
	if (newWidth > 0 && newWidth != _impl->layoutWidth) {
		_impl->relayout(newWidth);
	}
	return _impl->contentHeight;
}

void StickerPickerWidget::visibleTopBottomUpdated(int visibleTop, int visibleBottom) {
	Inner::visibleTopBottomUpdated(visibleTop, visibleBottom);
	_impl->visibleTop = visibleTop;
	_impl->visibleBottom = visibleBottom;
	_impl->syncFooterActive();
}

void StickerPickerWidget::resizeEvent(QResizeEvent *e) {
	Inner::resizeEvent(e);
	if (width() > 0 && width() != _impl->layoutWidth) {
		_impl->relayout(width());
	}
}

void StickerPickerWidget::paintEvent(QPaintEvent *e) {
	QPainter p(this);
	const auto clip = e->rect();
	p.fillRect(clip, st().bg);
	auto hq = PainterHighQualityEnabler(p);

	// Section headers
	p.setFont(st::semiboldFont);
	for (auto i = 0; i < int(_impl->headers.size()); ++i) {
		const auto &h = _impl->headers[i];
		if (!h.rect.intersects(clip)) {
			continue;
		}
		p.setPen(st::windowSubTextFg);
		p.drawText(
			h.rect.adjusted(4, 0, h.isUserPack ? -32 : -4, 0),
			Qt::AlignLeft | Qt::AlignVCenter,
			h.title);
		if (h.isUserPack) {
			if (_impl->hoveredAddHeader == i) {
				p.setPen(Qt::NoPen);
				p.setBrush(st::windowBgOver);
				p.drawEllipse(h.addBtnRect);
			}
			const auto &icon = st::settingsIconAdd;
			icon.paint(
				p,
				h.addBtnRect.x() + (h.addBtnRect.width() - icon.width()) / 2,
				h.addBtnRect.y() + (h.addBtnRect.height() - icon.height()) / 2,
				width(),
				st::windowSubTextFg->c);
		}
	}

	// Sticker cells
	for (auto i = 0; i < int(_impl->cells.size()); ++i) {
		const auto &cell = _impl->cells[i];
		if (!cell.rect.intersects(clip)) {
			continue;
		}
		if (_impl->hoveredCell == i) {
			p.setPen(Qt::NoPen);
			p.setBrush(st::windowBgOver);
			p.drawRoundedRect(cell.rect.adjusted(2, 2, -2, -2), 8, 8);
		}
		const auto drawBox = cell.rect.adjusted(6, 6, -6, -6);
		const auto targetPx = std::max(24, std::min(drawBox.width(), drawBox.height()));

		if (IsTgsFile(cell.entry.path)
			|| IsGifFile(cell.entry.path)
			|| IsVideoStickerFile(cell.entry.path)) {
			if (auto *slot = _impl->animatedFor(cell.entry.path, targetPx)) {
				if (slot->lottie && slot->lottie->ready()) {
					const auto frame = slot->lottie->frame();
					if (!frame.isNull()) {
						const auto dpr = style::DevicePixelRatio();
						const auto sz = frame.size() / dpr;
						const auto x = drawBox.x() + (drawBox.width() - sz.width()) / 2;
						const auto y = drawBox.y() + (drawBox.height() - sz.height()) / 2;
						p.drawImage(QRect(x, y, sz.width(), sz.height()), frame);
						slot->lottie->markFrameShown();
					}
				} else if (slot->movie) {
					const auto frame = slot->movie->currentImage();
					if (!frame.isNull()) {
						const auto scaled = frame.size().scaled(
							drawBox.size(), Qt::KeepAspectRatio);
						const auto x = drawBox.x() + (drawBox.width() - scaled.width()) / 2;
						const auto y = drawBox.y() + (drawBox.height() - scaled.height()) / 2;
						p.drawImage(QRect(x, y, scaled.width(), scaled.height()), frame);
					}
				} else if (slot->clip && slot->clip->started()) {
					const auto sz = slot->clipSize.isEmpty()
						? QSize(targetPx, targetPx)
						: slot->clipSize;
					const auto req = Media::Clip::FrameRequest{
						.frame = sz,
						.outer = sz,
						.factor = style::DevicePixelRatio(),
						.keepAlpha = true,
					};
					const auto pauseAnim = _impl->paused && _impl->paused();
					const auto frame = pauseAnim
						? slot->clip->frameInfo(req, crl::now()).image
						: slot->clip->current(req, crl::now());
					if (!frame.isNull()) {
						const auto x = drawBox.x() + (drawBox.width() - sz.width()) / 2;
						const auto y = drawBox.y() + (drawBox.height() - sz.height()) / 2;
						p.drawImage(QRect(x, y, sz.width(), sz.height()), frame);
					}
				}
			}
		} else {
			const auto &pm = _impl->staticPixmapFor(cell.entry.path, targetPx);
			if (!pm.isNull()) {
				const auto sz = pm.deviceIndependentSize();
				const auto x = drawBox.x() + int(std::round((drawBox.width() - sz.width()) * 0.5));
				const auto y = drawBox.y() + int(std::round((drawBox.height() - sz.height()) * 0.5));
				p.drawPixmap(x, y, pm);
			}
		}
	}

	if (_impl->cells.empty() && _impl->headers.empty()) {
		p.setFont(st::normalFont);
		p.setPen(st::windowSubTextFg);
		const auto searchH = _impl->search ? _impl->search->height() : 0;
		p.drawText(
			QRect(16, searchH + 40, width() - 32, 60),
			Qt::AlignCenter | Qt::TextWordWrap,
			_impl->query.isEmpty()
				? u"No stickers yet. Click + below to add a sticker pack."_q
				: u"No stickers matching \"%1\"."_q.arg(_impl->query));
	}
}

void StickerPickerWidget::mouseMoveEvent(QMouseEvent *e) {
	const auto pos = e->pos();
	auto nextCell = -1;
	for (auto i = 0; i < int(_impl->cells.size()); ++i) {
		if (_impl->cells[i].rect.contains(pos)) {
			nextCell = i;
			break;
		}
	}
	auto nextAdd = -1;
	if (nextCell < 0) {
		for (auto i = 0; i < int(_impl->headers.size()); ++i) {
			if (_impl->headers[i].isUserPack
				&& _impl->headers[i].addBtnRect.contains(pos)) {
				nextAdd = i;
				break;
			}
		}
	}
	if (nextCell != _impl->hoveredCell || nextAdd != _impl->hoveredAddHeader) {
		_impl->hoveredCell = nextCell;
		_impl->hoveredAddHeader = nextAdd;
		setCursor((nextCell >= 0 || nextAdd >= 0)
			? style::cur_pointer
			: style::cur_default);
		update();
	}
}

void StickerPickerWidget::mousePressEvent(QMouseEvent *e) {
	if (e->button() != Qt::LeftButton) {
		return;
	}
	_impl->pressedCell = _impl->hoveredCell;
	if (_impl->hoveredAddHeader >= 0
		&& _impl->hoveredAddHeader < int(_impl->headers.size())) {
		_impl->importFilesIntoPack(_impl->headers[_impl->hoveredAddHeader].title);
	}
}

void StickerPickerWidget::mouseReleaseEvent(QMouseEvent *e) {
	if (e->button() != Qt::LeftButton) {
		return;
	}
	const auto pressed = std::exchange(_impl->pressedCell, -1);
	if (pressed >= 0
		&& pressed == _impl->hoveredCell
		&& pressed < int(_impl->cells.size())) {
		_impl->sendSticker(_impl->cells[pressed].entry);
	}
}

void StickerPickerWidget::leaveEventHook(QEvent *) {
	if (_impl->hoveredCell != -1 || _impl->hoveredAddHeader != -1) {
		_impl->hoveredCell = -1;
		_impl->hoveredAddHeader = -1;
		update();
	}
}

void StickerPickerWidget::contextMenuEvent(QContextMenuEvent *e) {
	const auto pos = e->pos();
	auto idx = -1;
	for (auto i = 0; i < int(_impl->cells.size()); ++i) {
		if (_impl->cells[i].rect.contains(pos)) {
			idx = i;
			break;
		}
	}
	if (idx < 0) {
		return;
	}
	const auto entry = _impl->cells[idx].entry;
	_impl->menu = base::make_unique_q<Ui::PopupMenu>(this, st::popupMenuWithIcons);
	_impl->menu->addAction(u"Send Sticker"_q, [=] {
		_impl->sendSticker(entry);
	}, &st::menuIconStickers);
	if (!entry.isBuiltIn && !entry.packDir.isEmpty()) {
		_impl->menu->addSeparator();
		_impl->menu->addAction(u"Remove from Pack"_q, [=] {
			QFile::remove(entry.path);
			_impl->pixmapCache.erase(entry.path);
			_impl->animCache.erase(entry.path);
			_impl->reloadPacks();
		}, &st::menuIconDelete);
	}
	_impl->menu->popup(e->globalPos());
	e->accept();
}

namespace {

class StickerPreviewWidget final : public Ui::RpWidget {
public:
	StickerPreviewWidget(
		QWidget *parent,
		const QString &filePath,
		not_null<DocumentData*> document)
	: RpWidget(parent)
	, _filePath(filePath)
	, _media(document->createMediaView()) {
		resize(width(), 200);
		const auto boxSize = QSize(184, 184);
		if (IsTgsFile(filePath)) {
			QFile f(filePath);
			if (f.open(QIODevice::ReadOnly)) {
				const auto bytes = f.readAll();
				if (!bytes.isEmpty()) {
					_lottie = std::make_unique<Lottie::SinglePlayer>(
						bytes,
						Lottie::FrameRequest{ boxSize * style::DevicePixelRatio() });
					_lottie->updates() | rpl::on_next([=] {
						update();
					}, lifetime());
				}
			}
		} else if (IsGifFile(filePath)) {
			_movie = std::make_unique<QMovie>(filePath);
			if (_movie->isValid()) {
				_movie->setCacheMode(QMovie::CacheAll);
				QObject::connect(_movie.get(), &QMovie::frameChanged, this, [=] {
					update();
				});
				_movie->start();
			} else {
				_movie.reset();
			}
		} else if (IsVideoStickerFile(filePath)) {
			const auto weak = base::make_weak(this);
			_clip = Media::Clip::MakeReader(
				filePath,
				[=](Media::Clip::Notification update) {
					if (!weak || !_clip) {
						return;
					}
					if (update == Media::Clip::Notification::Reinit) {
						if (_clip->state() == Media::Clip::State::Error) {
							_clip.setBad();
							return;
						}
						if (_clip->ready() && !_clip->started()) {
							const auto w = _clip->width();
							const auto h = _clip->height();
							const auto sz = (w > 0 && h > 0)
								? QSize(w, h).scaled(boxSize, Qt::KeepAspectRatio)
								: boxSize;
							_clipSize = sz;
							_clip->start({
								.frame = sz,
								.outer = sz,
								.factor = style::DevicePixelRatio(),
								.keepAlpha = true,
							});
						}
					}
					this->update();
				});
		} else {
			QImageReader reader(filePath);
			reader.setAutoTransform(true);
			const auto img = reader.read();
			if (!img.isNull()) {
				const auto dpr = style::DevicePixelRatio();
				const auto scaled = img.scaled(
					boxSize * dpr,
					Qt::KeepAspectRatio,
					Qt::SmoothTransformation);
				_pixmap = QPixmap::fromImage(scaled);
				_pixmap.setDevicePixelRatio(dpr);
			}
		}
		if (_pixmap.isNull() && !_lottie && !_movie && !_clip && _media) {
			_media->automaticLoad(Data::FileOrigin(), nullptr);
			if (const auto large = _media->getStickerLarge()) {
				_pixmap = large->pix(boxSize);
			} else if (const auto good = _media->goodThumbnail()) {
				_pixmap = good->pix(boxSize);
			} else if (const auto thumb = _media->thumbnail()) {
				_pixmap = thumb->pix(boxSize);
			}
		}
	}

protected:
	void paintEvent(QPaintEvent *) override {
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, true);
		p.setRenderHint(QPainter::SmoothPixmapTransform, true);
		const auto avail = rect().marginsRemoved(style::margins(8, 8, 8, 8));
		if (_lottie && _lottie->ready()) {
			auto frame = _lottie->frame();
			if (!frame.isNull()) {
				const auto logical = frame.size() / style::DevicePixelRatio();
				const auto fitted = logical.scaled(avail.size(), Qt::KeepAspectRatio);
				const auto target = QRect(
					avail.x() + (avail.width() - fitted.width()) / 2,
					avail.y() + (avail.height() - fitted.height()) / 2,
					fitted.width(),
					fitted.height());
				p.drawImage(target, frame);
				_lottie->markFrameShown();
				return;
			}
		}
		if (_movie && _movie->isValid()) {
			const auto frame = _movie->currentPixmap();
			if (!frame.isNull()) {
				const auto fitted = frame.size().scaled(avail.size(), Qt::KeepAspectRatio);
				const auto target = QRect(
					avail.x() + (avail.width() - fitted.width()) / 2,
					avail.y() + (avail.height() - fitted.height()) / 2,
					fitted.width(),
					fitted.height());
				p.drawPixmap(target, frame);
				return;
			}
		}
		if (_clip && _clip->started()) {
			const auto sz = _clipSize.isEmpty() ? avail.size() : _clipSize;
			const auto frame = _clip->current({
				.frame = sz,
				.outer = sz,
				.factor = style::DevicePixelRatio(),
				.keepAlpha = true,
			}, crl::now());
			if (!frame.isNull()) {
				const auto fitted = sz.scaled(avail.size(), Qt::KeepAspectRatio);
				const auto target = QRect(
					avail.x() + (avail.width() - fitted.width()) / 2,
					avail.y() + (avail.height() - fitted.height()) / 2,
					fitted.width(),
					fitted.height());
				p.drawImage(target, frame);
				return;
			}
		}
		if (!_pixmap.isNull()) {
			const auto logical = _pixmap.size() / _pixmap.devicePixelRatio();
			const auto fitted = logical.scaled(avail.size(), Qt::KeepAspectRatio);
			const auto target = QRect(
				avail.x() + (avail.width() - fitted.width()) / 2,
				avail.y() + (avail.height() - fitted.height()) / 2,
				fitted.width(),
				fitted.height());
			p.drawPixmap(target, _pixmap);
		}
	}

private:
	QString _filePath;
	std::shared_ptr<Data::DocumentMedia> _media;
	std::unique_ptr<Lottie::SinglePlayer> _lottie;
	std::unique_ptr<QMovie> _movie;
	Media::Clip::ReaderPointer _clip;
	QSize _clipSize;
	QPixmap _pixmap;

};

} // namespace

void ShowSaveStickerBox(
		std::shared_ptr<Ui::Show> show,
		not_null<DocumentData*> document) {
	if (!show) {
		return;
	}
	const auto filePath = document->filepath(true);
	if (filePath.isEmpty() || !QFileInfo::exists(filePath)) {
		show->showToast(u"Sticker file is not available locally yet."_q);
		return;
	}
	show->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Sticker"_q));
		box->setWidth(st::boxWidth);
		const auto side = st::boxRowPadding.left();

		box->addRow(
			object_ptr<StickerPreviewWidget>(box, filePath, document),
			style::margins(side, st::defaultVerticalListSkip, side, st::defaultVerticalListSkip));

		QStringList ownPacks;
		const auto ownRoot = CurrentAccountStickersDir();
		if (!ownRoot.isEmpty()) {
			QDir rootDir(ownRoot);
			const auto dirs = rootDir.entryInfoList(
				QDir::Dirs | QDir::NoDotAndDotDot,
				QDir::Name | QDir::IgnoreCase);
			for (const auto &dirInfo : dirs) {
				if (IsPlainPackName(dirInfo.fileName())) {
					ownPacks.push_back(dirInfo.fileName());
				}
			}
		}

		const auto defaultPack = ownPacks.contains(u"Saved"_q, Qt::CaseInsensitive)
			? u"Saved"_q
			: (ownPacks.isEmpty() ? u"Saved"_q : ownPacks.front());

		const auto packInput = box->addRow(
			object_ptr<Ui::InputField>(
				box,
				st::defaultInputField,
				rpl::single(u"Sticker pack name"_q),
				defaultPack),
			style::margins(side, 0, side, st::defaultVerticalListSkip));

		if (!ownPacks.isEmpty()) {
			Ui::AddSkip(box->verticalLayout(), st::defaultVerticalListSkip / 2);
			Ui::AddSubsectionTitle(box->verticalLayout(), rpl::single(u"Your Sticker Packs"_q));
			for (const auto &packName : ownPacks) {
				const auto btn = box->addRow(
					object_ptr<Ui::SettingsButton>(
						box,
						rpl::single(packName),
						st::settingsButtonNoIcon),
					style::margins(0, 0, 0, 0));
				btn->setClickedCallback([=] {
					packInput->setText(packName);
				});
			}
		}

		const auto doSave = [=] {
			const auto packName = packInput->getLastText().trimmed();
			if (!IsPlainPackName(packName)) {
				packInput->showError();
				show->showToast(u"Enter a valid sticker pack name."_q);
				return;
			}
			QString err;
			auto alreadyExists = false;
			if (!ImportStickerFileToPack(filePath, packName, &err, &alreadyExists)) {
				show->showToast(err.isEmpty() ? u"Could not save sticker."_q : err);
				return;
			}
			StickersChangedStream().fire({});
			show->showToast(alreadyExists
				? u"Already in \"%1\"."_q.arg(packName)
				: u"Added to \"%1\"."_q.arg(packName));
			box->closeBox();
		};

		packInput->submits() | rpl::on_next(doSave, packInput->lifetime());

		box->addButton(rpl::single(u"Add to Stickers"_q), doSave);
		box->addButton(tr::lng_close(), [=] { box->closeBox(); });
	}));
}

} // namespace Delta
