/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#pragma once

#include "chat_helpers/tabbed_selector.h"

#include <rpl/producer.h>

class DocumentData;
class PeerData;

namespace Ui {
class Show;
} // namespace Ui

namespace Delta {

// App-wide KLIPY GIF search settings.
// Off by default; nothing reaches KLIPY until enabled and the GIF tab is open.
[[nodiscard]] bool GifSearchEnabled();
void SetGifSearchEnabled(bool enabled);

[[nodiscard]] QString KlipyApiKey();
void SetKlipyApiKey(const QString &key);
[[nodiscard]] bool HasKlipyApiKey();
[[nodiscard]] QString MaskedKlipyApiKey();

[[nodiscard]] rpl::producer<> GifSettingsChanged();

void ShowKlipyApiKeyBox(
	std::shared_ptr<Ui::Show> show,
	Fn<void()> saved = nullptr);

void SaveGifToLibrary(
	std::shared_ptr<Ui::Show> show,
	not_null<DocumentData*> document);

class GifPickerWidget final : public ChatHelpers::TabbedSelector::Inner {
public:
	GifPickerWidget(
		QWidget *parent,
		std::shared_ptr<ChatHelpers::Show> show,
		Fn<bool()> paused,
		const style::EmojiPan &st);
	~GifPickerWidget() override;

	void setTargetPeer(PeerData *peer);
	[[nodiscard]] rpl::producer<> cancelRequests() const;

	void refreshRecent() override;
	void clearSelection() override;
	void afterShown() override;
	void beforeHiding() override;
	object_ptr<ChatHelpers::TabbedSelector::InnerFooter> createFooter() override;

protected:
	void paintEvent(QPaintEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void mouseReleaseEvent(QMouseEvent *e) override;
	void contextMenuEvent(QContextMenuEvent *e) override;
	void leaveEventHook(QEvent *e) override;
	void visibleTopBottomUpdated(int visibleTop, int visibleBottom) override;
	int countDesiredHeight(int newWidth) override;
	ChatHelpers::TabbedSelector::InnerFooter *getFooter() const override;
	void processHideFinished() override;
	void processPanelHideFinished() override;

private:
	struct Impl;
	std::unique_ptr<Impl> _impl;
};

} // namespace Delta
