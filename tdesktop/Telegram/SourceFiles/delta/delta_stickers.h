/*
This file is part of Delta Tel, a Telegram Desktop based Delta Chat client.
*/
#pragma once

#include "chat_helpers/tabbed_selector.h"

#include <QtCore/QString>
#include <memory>

class DocumentData;
class PeerData;

namespace ChatHelpers {
class Show;
} // namespace ChatHelpers

namespace Ui {
class Show;
} // namespace Ui

namespace Delta {

class StickerPickerWidget final : public ChatHelpers::TabbedSelector::Inner {
public:
	StickerPickerWidget(
		QWidget *parent,
		std::shared_ptr<ChatHelpers::Show> show,
		Fn<bool()> paused,
		const style::EmojiPan &st);
	~StickerPickerWidget() override;

	void setTargetPeer(PeerData *peer);

	void refreshRecent() override;
	void clearSelection() override;
	object_ptr<ChatHelpers::TabbedSelector::InnerFooter> createFooter() override;
	ChatHelpers::TabbedSelector::InnerFooter *getFooter() const override;

	void afterShown() override;
	void beforeHiding() override;
	void processHideFinished() override;
	void processPanelHideFinished() override;

	[[nodiscard]] rpl::producer<> cancelRequests() const;

protected:
	int countDesiredHeight(int newWidth) override;
	void visibleTopBottomUpdated(int visibleTop, int visibleBottom) override;
	void paintEvent(QPaintEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void mouseReleaseEvent(QMouseEvent *e) override;
	void leaveEventHook(QEvent *e) override;
	void contextMenuEvent(QContextMenuEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;

private:
	struct Impl;
	std::unique_ptr<Impl> _impl;

};

void ShowSaveStickerBox(
	std::shared_ptr<Ui::Show> show,
	not_null<DocumentData*> document);

} // namespace Delta
