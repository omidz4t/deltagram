// This file is part of Desktop App Toolkit,
// a set of libraries for developing nice desktop applications.
//
// For license and copyright information please follow this link:
// https://github.com/desktop-app/legal/blob/master/LEGAL
//
#include "ui/platform/ui_platform_utility.h"
#include "ui/platform/ui_platform_window.h"
#include "ui/platform/ui_platform_window_title.h"
#include "ui/qt_object_factory.h"

#include <QtGui/QWindow>
#include <QtGui/QWindowStateChangeEvent>
#include <QtWidgets/QVBoxLayout>

namespace Ui::Platform {
namespace {

class AndroidWindowHelper final : public BasicWindowHelper {
public:
	explicit AndroidWindowHelper(not_null<RpWidget*> window)
	: BasicWindowHelper(window)
	, _body(CreateChild<RpWidget>(window.get())) {
		window->setAttribute(Qt::WA_ContentsMarginsRespectsSafeArea);
		const auto layout = new QVBoxLayout(window.get());
		layout->setSizeConstraint(QLayout::SetNoConstraint);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->addWidget(_body);
	}

	not_null<RpWidget*> body() override {
		return _body;
	}

private:
	void setupBodyTitleAreaEvents() override {
		// Moving or resizing the Activity is handled by Android's window manager.
	}

	const not_null<RpWidget*> _body;
};

} // namespace

bool TranslucentWindowsSupported() {
	return true;
}

bool NativeWindowFrameSupported() {
	return false;
}

bool WindowMarginsSupported() {
	return false;
}

void SetWindowMargins(not_null<QWidget*>, const QMargins &) {
	// Android's activity owns the system window insets.
}

void ShowWindowMenu(not_null<QWidget*>, const QPoint &) {
	// Android has no system menu for an individual Qt window.
}

void IgnoreAllActivation(not_null<QWidget*> widget) {
	widget->setAttribute(Qt::WA_ShowWithoutActivating);
	widget->setWindowFlag(Qt::WindowDoesNotAcceptFocus);
}

void ClearTransientParent(not_null<QWidget*> widget) {
	if (const auto window = widget->windowHandle()) {
		window->setTransientParent(nullptr);
	}
}

void SetForeignTransientParent(not_null<QWidget*>, const ForeignParent &) {
	// The foreign-parent descriptor contains only X11 and Wayland handles.
}

std::unique_ptr<BasicWindowHelper> CreateSpecialWindowHelper(
		not_null<RpWidget*> window) {
	return std::make_unique<AndroidWindowHelper>(window);
}

std::shared_ptr<TitleControlsLayout> TitleControlsLayout::Create() {
	return std::shared_ptr<TitleControlsLayout>(new TitleControlsLayout({
		.right = { TitleControls::Control::Close },
	}));
}

rpl::producer<FullScreenEvent> FullScreenEvents(not_null<RpWidget*> window) {
	return window->events()
		| rpl::filter([=](not_null<QEvent*> event) {
			return (event->type() == QEvent::WindowStateChange)
				&& (static_cast<QWindowStateChangeEvent*>(event.get()
					)->oldState().testFlag(Qt::WindowFullScreen) != window->isFullScreen());
		})
		| rpl::map([=] {
			return window->isFullScreen()
				? FullScreenEvent::DidEnter
				: FullScreenEvent::DidExit;
		});
}

} // namespace Ui::Platform
