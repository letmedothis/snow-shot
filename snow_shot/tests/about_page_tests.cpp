#include "snow_shot/presentation/components/aboutpagewidget.h"
#include "snow_shot/presentation/components/contentcardwidget.h"
#include "snow_shot/presentation/components/maincontentheaderwidget.h"
#include "snow_shot/presentation/components/sidebarwidget.h"
#include "snow_shot/presentation/globalshortcutmanager.h"
#include "snow_shot/presentation/languagemanager.h"
#include "snow_shot/presentation/mainwindow.h"
#include "snow_shot/presentation/settings/settingsbackend.h"
#include "snow_shot/presentation/settings/settingsruntimesession.h"
#include "snow_shot/presentation/settings/settingssearchindex.h"
#include "snow_shot/presentation/styles/thememanager.h"
#include "snow_shot/storage/applicationstorage.h"
#include "snow_shot/storage/configurationschema.h"

#include "widgets/button.h"
#include "widgets/divider.h"
#include "widgets/progress.h"
#include "widgets/spin.h"
#include "theme/theme.h"
#include "widgets/navigation_menu.h"
#include "widgets/scroll_area.h"
#include "widgets/select.h"
#include "widgets/tabs.h"

#include <QApplication>
#include <QAbstractButton>
#include <QClipboard>
#include <QDir>
#include <QEnterEvent>
#include <QEvent>
#include <QEventLoop>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGraphicsDropShadowEffect>
#include <QJsonObject>
#include <QJsonArray>
#include <QLabel>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPointer>
#include <QScreen>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QStringList>
#include <QTemporaryDir>
#include <QTimer>
#include <QTranslator>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <iostream>

namespace settings = snow_shot::presentation::settings;
namespace styles = snow_shot::presentation::styles;

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

QString expectedTranslation(const QTranslator& catalog, const QString& locale, const char* context,
                            const char* source) {
    // English identity entries are intentionally omitted from the compact source catalog.
    // Keep requiring real localized entries while exercising Qt's normal source fallback.
    require(locale == QStringLiteral("en_US") || !catalog.translate(context, source).isEmpty(),
            "localized About UI text must exist in the compiled catalog");
    return QCoreApplication::translate(context, source);
}

void flushEvents() {
    // A resize can enqueue a second layout pass after the responsive grid has changed columns.
    for (int pass = 0; pass < 4; ++pass) {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCoreApplication::processEvents();
    }
}

template <typename T> T* child(QObject& parent, const char* name) {
    auto* result = parent.findChild<T*>(QString::fromLatin1(name));
    require(result != nullptr, name);
    return result;
}

void snapshot(QWidget& widget, const QString& name) {
    const QString directory = qEnvironmentVariable("SNOW_SHOT_ABOUT_SNAPSHOT_DIR");
    if (!directory.isEmpty()) {
        require(QDir().mkpath(directory), "create About preview directory");
        require(widget.grab().save(QDir(directory).filePath(name + QStringLiteral(".png"))),
                "save About preview");
    }
}

void brandImagesFollowTheScreenWithoutResizing() {
    const auto screens = QGuiApplication::screens();
    require(screens.size() == 2 && screens.first()->devicePixelRatio() == 1 &&
                screens.last()->devicePixelRatio() == 2,
            "the About fixture needs a 1x and a 2x screen");
    QWidget window;
    window.resize(700, 540);
    AboutPageWidget page(&window);
    page.resize(window.size());
    auto* viewport = child<adqt::widgets::AdScrollArea>(page, "pageScrollArea")->viewport();
    window.show();
    flushEvents();
    const auto initialSize = viewport->size();
    for (auto* screen : {screens.first(), screens.last(), screens.first()}) {
        window.move(screen->geometry().topLeft() + QPoint(100, 100));
        flushEvents();
        require(window.screen() == screen && viewport->size() == initialSize,
                "moving screens leaves the logical About viewport unchanged");
        for (const auto* name : {"aboutProductName", "aboutLogo"}) {
            auto* label = child<QLabel>(page, name);
            require(!label->pixmap().isNull() &&
                        label->pixmap().devicePixelRatio() == screen->devicePixelRatio(),
                    "About artwork uses the destination screen's pixel ratio without a resize");
        }
    }
}

void versionIsExactSelectableAndCopyable() {
    const QString version = QStringLiteral("12.34.56-beta.7+build.89");
    QCoreApplication::setApplicationVersion(version);
    AboutPageWidget page;
    auto* value = child<QLabel>(page, "aboutVersionValue");
    auto* copy = child<adqt::widgets::AdButton>(page, "aboutCopyVersion");
    require(value->text() == version, "display the complete version including prerelease metadata");
    require(value->accessibleName().contains(version), "screen readers can identify the version");
    require(value->textFormat() == Qt::PlainText &&
                value->textInteractionFlags().testFlag(Qt::TextSelectableByKeyboard) &&
                value->textInteractionFlags().testFlag(Qt::TextSelectableByMouse),
            "version is plain text and selectable with mouse and keyboard");
    require(copy->isEnabled() && copy->focusPolicy() == Qt::StrongFocus,
            "copy action is keyboard accessible");
    require(!child<QLabel>(page, "aboutPreviewBadge")->isHidden(),
            "prerelease versions carry a preview badge");
    const auto* copyIcon = copy->iconRef().descriptor();
    require(copyIcon && copy->text().isEmpty(), "the version row uses an icon-only copy action");
    copy->click();
    require(QApplication::clipboard()->text() == version, "copy the exact displayed version");
    require(copy->accessibleName() == QStringLiteral("Copied") && copy->iconRef().isValid() &&
                copy->iconRef().descriptor() != copyIcon,
            "show accessible copy feedback");
    auto* timer = child<QTimer>(page, "aboutCopyFeedbackTimer");
    require(timer != nullptr && timer->isActive(), "copy feedback expires");
    timer->stop();
    require(QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection),
            "simulate feedback timeout without waiting");
    require(copy->accessibleName() == QStringLiteral("Copy version number") &&
                copy->iconRef().descriptor() == copyIcon,
            "restore the copy action after feedback");
}

void absentVersionDoesNotInventARelease() {
    for (const QString& version : {QString(), QStringLiteral("   ")}) {
        QCoreApplication::setApplicationVersion(version);
        AboutPageWidget page;
        require(child<QLabel>(page, "aboutVersionValue")->text() == QStringLiteral("Unavailable"),
                "missing version uses a translated fallback");
        require(!child<adqt::widgets::AdButton>(page, "aboutCopyVersion")->isEnabled(),
                "missing version cannot be copied");
        require(child<QLabel>(page, "aboutPreviewBadge")->isHidden(),
                "missing versions do not claim to be preview releases");
    }
}

void stableVersionsDoNotClaimToBePreviews() {
    for (const QString& version :
         {QStringLiteral("1.0.0"), QStringLiteral("1.0.0+build-beta.89")}) {
        QCoreApplication::setApplicationVersion(version);
        AboutPageWidget page;
        require(child<QLabel>(page, "aboutPreviewBadge")->isHidden(),
                "stable releases remain stable even with hyphens in build metadata");
        require(child<QLabel>(page, "aboutVersionValue")->text() == version,
                "stable releases preserve build metadata");
    }
}

void wrappedVersionAndPreviewBadgeFit() {
    QCoreApplication::setApplicationVersion(QStringLiteral("12.34.56-beta.7+build.89"));
    auto& manager = styles::ThemeManager::instance();
    const int initialFontSize = manager.appFontSize();
    AboutPageWidget page;
    page.resize(360, 540);
    page.show();
    auto* value = child<QLabel>(page, "aboutVersionValue");
    auto* badge = child<QLabel>(page, "aboutPreviewBadge");
    auto* notes = child<QAbstractButton>(page, "aboutReleaseNotes");
    QTranslator translator;
    require(translator.load(QStringLiteral(SNOW_SHOT_TEST_TRANSLATIONS_DIR "/snow_shot_ru.qm")),
            "load the long Russian preview label");
    QCoreApplication::installTranslator(&translator);
    flushEvents();
    require(badge->isVisible() && badge->height() >= badge->heightForWidth(badge->width()) &&
                badge->geometry().top() > value->geometry().bottom() &&
                badge->geometry().bottom() < notes->geometry().top(),
            "the entire translated preview badge fits between the version and changelog");
    page.resize(260, 540);
    for (const int size : {24, 32}) {
        require(manager.setAppFontSize(size), "enable large version text");
        flushEvents();
        for (auto* label : {value, badge}) {
            require(label->width() >= label->minimumSizeHint().width() &&
                        label->height() >= label->heightForWidth(label->width()),
                    "each wrapped label fits its longest word and all its lines");
        }
        require(value->wordWrap() && value->geometry().bottom() < badge->geometry().top() &&
                    badge->geometry().bottom() < notes->geometry().top(),
                "the prerelease suffix and translated badge stay visible when both wrap");
    }
    page.resize(900, 540);
    flushEvents();
    const auto& metric = manager.themeColorScheme().metricAlias;
    require(value->font().pixelSize() == metric.fontSize &&
                badge->font().pixelSize() == metric.fontSizeSM,
            "widening the page restores the requested font sizes");
    QCoreApplication::removeTranslator(&translator);
    require(manager.setAppFontSize(initialFontSize), "restore the About font size");
    page.resize(700, 540);
    flushEvents();
    require(!value->wordWrap() && value->height() < 2 * value->fontMetrics().height() &&
                value->geometry().right() < badge->geometry().left(),
            "returning to a wide page restores the single version row");
}

void projectLinksFitWithoutCards() {
    using adqt::widgets::AdButton;
    AboutPageWidget page;
    page.show();
    auto* scroll = child<adqt::widgets::AdScrollArea>(page, "pageScrollArea");
    for (const int width : {700, 360, 700}) {
        page.resize(width, 540);
        flushEvents();
        QList<QRect> links;
        for (const char* name :
             {"aboutDownloads", "aboutSourceCode", "aboutFeedback", "aboutGuide"}) {
            auto* button = child<AdButton>(page, name);
            require(button->buttonStyle() == AdButton::ButtonStyle::Link &&
                        button->accentRole() == AdButton::AccentRole::Neutral &&
                        button->iconRef().isValid() && button->text() == button->accessibleName() &&
                        button->findChildren<QLabel*>().isEmpty(),
                    "resource links use standard icon and text buttons without descriptions");
            const QRect bounds(button->mapTo(scroll->widget(), QPoint()), button->size());
            require(scroll->widget()->rect().contains(bounds) &&
                        bounds.width() >= button->sizeHint().width(),
                    "the entire link label fits inside the page");
            for (const auto& other : links) {
                require(!bounds.intersects(other), "resource links never overlap");
            }
            links.append(bounds);
        }
        require((links.first().top() == links.last().top()) == (width == 700),
                "resource links wrap at narrow widths and return to a single row");
    }
    for (const char* name : {"aboutDownloads", "aboutNotices"}) {
        auto* button = child<AdButton>(page, name);
        const auto geometry = button->geometry();
        QEnterEvent enter(QPointF(1, 1), QPointF(1, 1), QPointF(1, 1));
        QCoreApplication::sendEvent(button, &enter);
        require(button->accentRole() == AdButton::AccentRole::Primary,
                "hover highlights resource and policy links");
        QEvent leave(QEvent::Leave);
        QCoreApplication::sendEvent(button, &leave);
        flushEvents();
        require(button->accentRole() == AdButton::AccentRole::Neutral &&
                    button->geometry() == geometry,
                "links return to their neutral style without affecting layout");
    }
}

void projectLinksAreExplicitAccessibleAndRecoverable() {
    QList<QUrl> opened;
    bool canOpen = true;
    AboutPageWidget page(nullptr, [&](const QUrl& url) {
        opened.append(url);
        return canOpen;
    });
    page.resize(700, 540);
    page.show();
    flushEvents();
    require(opened.isEmpty(), "About does not open links or check for updates on construction");
    snapshot(page, QStringLiteral("about-actions"));
    const QString project = QStringLiteral(SNOW_SHOT_TEST_PROJECT_URL);
    const std::array<std::pair<const char*, QUrl>, 7> links{{
        {"aboutDownloads", QUrl(project + QStringLiteral("/actions/workflows/windows.yml"))},
        {"aboutSourceCode", QUrl(project)},
        {"aboutFeedback", QUrl(project + QStringLiteral("/issues"))},
        {"aboutReleaseNotes", QUrl(project + QStringLiteral("/blob/main/CHANGELOG.md"))},
        {"aboutGuide", QUrl(project + QStringLiteral("/blob/main/README.md"))},
        {"aboutNotices",
         QUrl(project + QStringLiteral("/blob/main/snow_shot/THIRD_PARTY_NOTICES.md"))},
        {"aboutLicenseLink", QUrl(project + QStringLiteral("/blob/main/LICENSE.md"))},
    }};
    for (const auto& [name, url] : links) {
        auto* button = child<QAbstractButton>(page, name);
        require(button->focusPolicy() == Qt::StrongFocus && !button->accessibleName().isEmpty(),
                "every project action is named and keyboard accessible");
        require(button->toolTip().section(u'\n', -1) == url.toDisplayString(),
                "project actions expose their exact destinations");
        button->setFocus();
        for (const auto key : {Qt::Key_Space, Qt::Key_Return}) {
            const auto previousCount = opened.size();
            QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier);
            QKeyEvent release(QEvent::KeyRelease, key, Qt::NoModifier);
            QCoreApplication::sendEvent(button, &press);
            QCoreApplication::sendEvent(button, &release);
            require(opened.size() == previousCount + 1 && opened.back() == url,
                    "Space and Enter open exactly the requested project destination");
        }
    }
    page.resize(360, 240);
    flushEvents();
    canOpen = false;
    child<QAbstractButton>(page, "aboutDownloads")->click();
    flushEvents();
    auto* error = child<QLabel>(page, "aboutLinkError");
    require(!error->isHidden() && error->text().contains(links.front().second.toDisplayString()) &&
                error->textInteractionFlags().testFlag(Qt::TextSelectableByKeyboard),
            "failed browser launches show the selectable destination without a modal dialog");
    auto* scroll = child<adqt::widgets::AdScrollArea>(page, "pageScrollArea");
    require(scroll->viewport()->rect().contains(
                QRect(error->mapTo(scroll->viewport(), QPoint()), error->size())),
            "link failures are scrolled into view after the narrow layout has settled");
    for (const QString& locale : {QStringLiteral("en_US"), QStringLiteral("zh_CN"),
                                  QStringLiteral("zh_TW"), QStringLiteral("ru")}) {
        QTranslator translator;
        require(translator.load(QStringLiteral(SNOW_SHOT_TEST_TRANSLATIONS_DIR) +
                                QStringLiteral("/snow_shot_%1.qm").arg(locale)),
                "load link failure translation");
        QCoreApplication::installTranslator(&translator);
        flushEvents();
        require(error->text() ==
                    expectedTranslation(translator, locale, "AboutPageWidget",
                                        "Could not open the link. Open %1 in your browser")
                        .arg(links.front().second.toDisplayString()),
                "an existing link error retranslates and preserves its destination");
        QCoreApplication::removeTranslator(&translator);
        flushEvents();
    }
    canOpen = true;
    child<QAbstractButton>(page, "aboutDownloads")->click();
    require(error->isHidden() && error->text().isEmpty(), "successful retries clear link errors");
    page.hide();
}

void projectLinksRemainStableAcrossLanguages() {
    QList<QUrl> opened;
    AboutPageWidget page(nullptr, [&](const QUrl& url) {
        opened.append(url);
        return true;
    });
    page.resize(700, 540);
    page.show();
    auto& languages = snow_shot::presentation::LanguageManager::instance();
    const QString previousLanguage = languages.languagePreference();
    const QString project = QStringLiteral(SNOW_SHOT_TEST_PROJECT_URL);
    for (const auto* locale : {"en_US", "zh_CN", "zh_TW", "ru"}) {
        require(languages.setLanguage(QString::fromLatin1(locale)), "select the About language");
        flushEvents();
        const std::pair<const char*, QUrl> links[] = {
            {"aboutDownloads", QUrl(project + QStringLiteral("/actions/workflows/windows.yml"))},
            {"aboutReleaseNotes", QUrl(project + QStringLiteral("/blob/main/CHANGELOG.md"))},
            {"aboutGuide", QUrl(project + QStringLiteral("/blob/main/README.md"))},
        };
        for (const auto& [name, url] : links) {
            auto* button = child<QAbstractButton>(page, name);
            require(button->toolTip() == url.toDisplayString(),
                    "the website tooltip follows the current application language");
            const auto previousCount = opened.size();
            button->click();
            require(opened.size() == previousCount + 1 && opened.back() == url,
                    "the About link opens the website page for the current application language");
        }
    }
    require(languages.setLanguage(previousLanguage), "restore the About language");
    flushEvents();
    page.hide();
}

void traySystemIconColorSettings() {
#ifdef Q_OS_MACOS
    snow_shot::presentation::GlobalShortcutManager shortcuts;
    settings::BuiltInSettingsBackend backend(shortcuts);
    const auto& registry = settings::builtInSettingsRegistry();
    settings::SettingsRuntimeSession session(registry, backend);
    constexpr auto binding = settings::SettingsSwitchBinding::TrayUseSystemIconColor;
    require(!backend.switchValue(binding), "macOS system icon coloring must default off");
    require(session.applySwitchValue(binding, true) && backend.switchValue(binding) &&
                snow_shot::storage::TraySettings().useSystemIconColor(),
            "the macOS switch must persist enabled system icon coloring through the backend");
    require(session.reset(settings::SettingsSectionReset::Tray) && !backend.switchValue(binding) &&
                !snow_shot::storage::TraySettings().useSystemIconColor(),
            "resetting tray settings must disable macOS system icon coloring");
#endif
}

void traySettingsAndFunctionNavigation() {
    const auto& registry = settings::builtInSettingsRegistry();
    snow_shot::presentation::GlobalShortcutManager shortcuts;
    settings::BuiltInSettingsBackend backend(shortcuts);
    settings::SettingsRuntimeSession session(registry, backend);
    const auto left = settings::SettingsSelectBinding::TrayLeftClickAction;
    const auto middle = settings::SettingsSelectBinding::TrayMiddleClickAction;
    require(backend.resetSection(settings::SettingsSectionReset::Tray), "reset tray settings");
    require(backend.selectValue(left).toString() == QStringLiteral("screenshot") &&
                backend.selectValue(middle).toString() == QStringLiteral("screenshot_fixed"),
            "tray reset must restore distinct defaults");
    for (const auto& action :
         {QStringLiteral("none"), QStringLiteral("screenshot"), QStringLiteral("show_main_window"),
          QStringLiteral("screenshot_copy"), QStringLiteral("screenshot_fixed"),
          QStringLiteral("pin_clipboard_content"), QStringLiteral("restore_last_closed_windows"),
          QStringLiteral("hide_show_all_windows"), QStringLiteral("open_capture_history"),
          QStringLiteral("open_pin_to_screen_management"),
          QStringLiteral("open_function_settings")}) {
        const auto previousMiddle = backend.selectValue(middle);
        require(backend.applySelectValue(left, action) && backend.selectValue(left) == action &&
                    backend.selectValue(middle) == previousMiddle,
                "left-click updates must preserve the middle-click choice");
        require(backend.applySelectValue(middle, action) && backend.selectValue(middle) == action &&
                    backend.selectValue(left) == action,
                "middle-click updates must preserve the left-click choice");
    }
    require(!backend.applySelectValue(middle, QStringLiteral("invalid")) &&
                backend.selectValue(middle).toString() == QStringLiteral("open_function_settings"),
            "invalid writes must preserve the last valid setting");
    auto& configuration = snow_shot::storage::ApplicationStorage::instance().configuration();
    constexpr auto darkIcon = settings::SettingsRadioBinding::TrayDarkIcon;
    constexpr auto darkCustomIcon = settings::SettingsFilePathBinding::TrayDarkCustomIcon;
    require(session.applyRadioValue(darkIcon, QStringLiteral("snow-light")) &&
                backend.radioValue(darkIcon) == QStringLiteral("snow-light") &&
                backend.radioValue(settings::SettingsRadioBinding::TrayIcon) ==
                    QStringLiteral("default") &&
                !session.applyRadioValue(darkIcon, QStringLiteral("invalid")) &&
                backend.radioValue(darkIcon) == QStringLiteral("snow-light"),
            "dark icon settings must have an independent validated radio binding");
    require(
        session.applyFilePathValue(darkCustomIcon, QStringLiteral("dark.png")) &&
            backend.filePathValue(darkCustomIcon) == QStringLiteral("dark.png") &&
            backend.filePathValue(settings::SettingsFilePathBinding::TrayCustomIcon).isEmpty() &&
            backend.filePathStatus(darkCustomIcon).isEmpty() &&
            !backend.filePathStatusError(darkCustomIcon),
        "dark custom icon paths must be independent from regular icons and skin status");
    require(
        configuration.setValues({{QStringLiteral("tray/enabled"), false},
                                 {QStringLiteral("tray/icon"), QStringLiteral("dark")},
                                 {QStringLiteral("tray/custom_icon"), QStringLiteral("test.ico")},
                                 {QStringLiteral("tray/menu_options"), QJsonArray{}}}),
        "modify the icon and menu settings in the merged tray section");
    // macOS omits middle-click from the tray section, so a reset leaves that value alone.
    const auto expectedMiddle = registry.fieldForSelect(middle)
                                    ? QStringLiteral("screenshot_fixed")
                                    : QStringLiteral("open_function_settings");
    require(session.reset(settings::SettingsSectionReset::Tray) &&
                backend.selectValue(left).toString() == QStringLiteral("screenshot") &&
                backend.selectValue(middle).toString() == expectedMiddle,
            "reset must restore the click actions exposed by the tray section");
    for (const QString& key :
         {QStringLiteral("tray/enabled"), QStringLiteral("tray/icon"),
          QStringLiteral("tray/custom_icon"), QStringLiteral("tray/dark_icon"),
          QStringLiteral("tray/dark_custom_icon"), QStringLiteral("tray/menu_options")}) {
        require(configuration.value(key) ==
                    snow_shot::storage::ConfigurationSchema::defaultValue(key),
                "the merged tray reset also restores its icon and menu settings");
    }
    MainWindow window(registry, session);
    window.showGeneralSettings();
    auto* generalCard = window.findChild<ContentCardWidget*>();
    require(generalCard != nullptr &&
                generalCard->currentLocation().pageId == QStringLiteral("general") &&
                generalCard->currentLocation().sectionId == QStringLiteral("language"),
            "the General settings action opens the new General page");
    window.hide();
    window.showScreenshotSettings();
    flushEvents();
    auto* card = window.findChild<ContentCardWidget*>();
    auto* sidebar = window.findChild<SidebarWidget*>();
    require(window.isVisible() && card != nullptr && sidebar != nullptr &&
                card->currentLocation().pageId == QStringLiteral("screenshots") &&
                card->currentLocation().sectionId == QStringLiteral("screenshot-settings") &&
                sidebar->currentRoute() == QStringLiteral("/settings/screenshots"),
            "function settings action must show a hidden window and navigate from another page");
    window.hide();
    window.showAbout();
    flushEvents();
    require(window.isVisible() && card->currentLocation().pageId == QStringLiteral("about") &&
                card->currentLocation().sectionId.isEmpty() &&
                sidebar->currentRoute() == QStringLiteral("/about"),
            "about navigation must show a hidden window and leave the settings pages");
    window.hide();
    window.showPinToScreenManagement();
    flushEvents();
    require(window.isVisible() &&
                card->currentLocation().pageId == QStringLiteral("pin-to-screen-management") &&
                sidebar->currentRoute() == QStringLiteral("/pin-to-screen-management"),
            "pinned management hotkey route must show its page from a hidden window");
    window.hide();
}

void mainNavigationSearchThemesAndLanguages() {
    // Earlier suites in this binary close windows, which now persists their
    // geometry; this suite asserts layout at the default window size.
    require(snow_shot::storage::ApplicationStorage::instance().configuration().setValue(
                QStringLiteral("interface/main_window_geometry"), QJsonObject()),
            "clear remembered main window geometry");
    QCoreApplication::setApplicationVersion(QStringLiteral(SNOW_SHOT_TEST_VERSION));
    const auto& registry = settings::builtInSettingsRegistry();
    require(registry.isValid(), "About preserves catalog validity");
    const auto* definition = registry.catalog().pageForRoute(QStringLiteral("/about"));
    require(definition != nullptr && definition->kind == settings::SettingsPageKind::About &&
                definition->sections.isEmpty(),
            "About is a dedicated page without settings sections");
    const auto resolved = registry.catalog().resolveLocation(
        {QStringLiteral("about"), QStringLiteral("stale-section"), QStringLiteral("stale-item")});
    require(resolved.pageId == QStringLiteral("about") && resolved.sectionId.isEmpty() &&
                resolved.itemId.isEmpty(),
            "About discards stale section and item locations");

    snow_shot::presentation::GlobalShortcutManager shortcuts;
    settings::BuiltInSettingsBackend backend(shortcuts);
    settings::SettingsRuntimeSession session(registry, backend);
    MainWindow window(registry, session);
    window.show();
    flushEvents();
    auto* sidebar = window.findChild<SidebarWidget*>();
    auto* card = window.findChild<ContentCardWidget*>();
    auto* header = window.findChild<MainContentHeaderWidget*>();
    require(sidebar != nullptr && card != nullptr && header != nullptr,
            "main interface components");
    auto* menu = sidebar->findChild<adqt::widgets::AdNavigationMenu*>();
    require(menu != nullptr, "main navigation menu");
    QModelIndex aboutIndex;
    for (int row = 0; row < menu->model()->rowCount(); ++row) {
        const auto index = menu->model()->index(row, 0);
        if (index.data(adqt::widgets::AdNavigationMenu::StableIdRole).toString() ==
            QStringLiteral("/about")) {
            aboutIndex = index;
            break;
        }
    }
    require(aboutIndex.isValid() && aboutIndex.data(Qt::DecorationRole).isValid(),
            "About has a top-level navigation item and icon");
    menu->activated(aboutIndex);
    flushEvents();
    auto* page = window.findChild<AboutPageWidget*>();
    require(page != nullptr && page->isVisible() &&
                card->currentRoute() == QStringLiteral("/about") &&
                sidebar->currentRoute() == QStringLiteral("/about"),
            "sidebar activation opens the About page in the main interface");
    require(card->currentSections().isEmpty() && header->isHidden() &&
                !child<adqt::widgets::AdTabs>(*header, "mainSectionTabs")->isVisible(),
            "About hides the entire content header when there are no section tabs");

    const settings::SettingsSearchIndex search(registry);
    const auto results = search.search(QStringLiteral("version"));
    const auto aboutResult = std::find_if(results.cbegin(), results.cend(), [](const auto& result) {
        return result.location.pageId == QStringLiteral("about");
    });
    require(aboutResult != results.cend(), "version search finds About");
    QPointer<AboutPageWidget> previous(page);
    card->setCurrentRoute(QStringLiteral("/settings/general-appearance"));
    flushEvents();
    require(previous.isNull(), "leaving About releases its page and connections");
    require(header->isVisible(), "returning to settings restores the section header");
    snapshot(window, QStringLiteral("navigation-search-with-tabs"));
    auto* searchSelect = sidebar->findChild<adqt::widgets::AdSelect*>();
    require(searchSelect != nullptr, "global search belongs to the navigation sidebar");
    searchSelect->selected(QStringLiteral("page:about"), QStringLiteral("About Snow Shot"));
    flushEvents();
    page = window.findChild<AboutPageWidget*>();
    require(page != nullptr && sidebar->currentRoute() == QStringLiteral("/about"),
            "search navigation opens About and synchronizes the sidebar");

    QImage lightWordmark;
    for (const auto appearance : {styles::ThemeAppearance::Light, styles::ThemeAppearance::Dark}) {
        styles::ThemeManager::instance().setThemeAppearance(appearance);
        flushEvents();
        const auto scheme = styles::ThemeManager::instance().themeColorScheme();
        auto* name = child<QLabel>(*page, "aboutProductName");
        const auto wordmark = name->pixmap();
        require(
            !wordmark.isNull() &&
                qFuzzyCompare(wordmark.devicePixelRatio(), name->devicePixelRatioF()) &&
                child<QLabel>(*page, "aboutVersionValue")->palette().color(QPalette::WindowText) ==
                    scheme.map.colorTextSecondary,
            "About renders the wordmark at display scale and styles the version for the theme");
        if (appearance == styles::ThemeAppearance::Light) {
            lightWordmark = wordmark.toImage();
        } else {
            require(lightWordmark != wordmark.toImage(), "the wordmark adapts to the dark theme");
        }
        require(child<QFrame>(*page, "aboutVersionPanel")
                    ->styleSheet()
                    .contains(scheme.map.colorFillQuaternary.name(QColor::HexArgb)),
                "compact version surface follows the neutral theme tokens");
        require(!child<QLabel>(*page, "aboutLogo")->pixmap().isNull(), "render the Snow Shot icon");
        auto* logo = child<QLabel>(*page, "aboutLogo");
        require(qFuzzyCompare(logo->pixmap().devicePixelRatio(), logo->devicePixelRatioF()),
                "the logo uses the current display pixel ratio");
        snapshot(window, appearance == styles::ThemeAppearance::Light
                             ? QStringLiteral("about-light")
                             : QStringLiteral("about-dark"));
    }

    styles::ThemeManager::instance().setThemeAppearance(styles::ThemeAppearance::Light);
    for (const QString& locale : {QStringLiteral("en_US"), QStringLiteral("zh_CN"),
                                  QStringLiteral("zh_TW"), QStringLiteral("ru")}) {
        QTranslator translator;
        require(translator.load(QStringLiteral(SNOW_SHOT_TEST_TRANSLATIONS_DIR) +
                                QStringLiteral("/snow_shot_%1.qm").arg(locale)),
                "load a compiled application translation catalog");
        QCoreApplication::installTranslator(&translator);
        flushEvents();
        require(searchSelect->placeholder() ==
                    expectedTranslation(translator, locale, "SidebarWidget", "Search function"),
                "sidebar search retranslates with each application catalog");
        const QString translatedTitle =
            expectedTranslation(translator, locale, "AboutPageWidget", "About Snow Shot");
        require(!translatedTitle.isEmpty() && page->accessibleName() == translatedTitle,
                "an open About page retranslates immediately");
        require(child<QLabel>(*page, "aboutVersionValue")->text() ==
                    QStringLiteral(SNOW_SHOT_TEST_VERSION),
                "language changes preserve the release version");
        require(child<QLabel>(*page, "aboutVersionPrefix")->text() ==
                    expectedTranslation(translator, locale, "AboutPageWidget", "Version"),
                "the version prefix follows the current language");
        require(
            child<adqt::widgets::AdButton>(*page, "aboutCopyVersion")->accessibleName() ==
                expectedTranslation(translator, locale, "AboutPageWidget", "Copy version number"),
            "copy action retranslates");
        require(child<QLabel>(*page, "aboutLicense")
                    ->text()
                    .contains(expectedTranslation(translator, locale, "AboutPageWidget",
                                                  "GNU General Public License v3.0 or later")),
                "license details retranslate");
        require(child<adqt::widgets::AdButton>(*page, "aboutLicenseLink")->text() ==
                    expectedTranslation(translator, locale, "AboutPageWidget", "License"),
                "the license link retranslates immediately");
        const auto licenseRect = child<QAbstractButton>(*page, "aboutLicenseLink")->geometry();
        const auto noticesRect = child<QAbstractButton>(*page, "aboutNotices")->geometry();
        require(licenseRect.top() == noticesRect.top() &&
                    licenseRect.right() < noticesRect.left(),
                "translated legal links share one row without overlap");
        require(child<QAbstractButton>(*page, "aboutDownloads")->accessibleName() ==
                        expectedTranslation(translator, locale, "AboutPageWidget",
                                            "Downloads") &&
                    child<QAbstractButton>(*page, "aboutFeedback")->text() ==
                        expectedTranslation(translator, locale, "AboutPageWidget", "Feedback"),
                "resource titles follow the active language");
        require(child<QAbstractButton>(*page, "aboutGuide")->text() ==
                    expectedTranslation(translator, locale, "AboutPageWidget", "User guide"),
                "the guide link retranslates");
        require(sidebar->currentRoute() == QStringLiteral("/about"),
                "translated navigation preserves About selection");
        auto* scroll = page->findChild<adqt::widgets::AdScrollArea*>();
        auto* menuScroll =
            sidebar->findChild<adqt::widgets::AdScrollArea*>(Qt::FindDirectChildrenOnly);
        if (menuScroll) {
            menuScroll->verticalScrollBar()->setValue(menuScroll->verticalScrollBar()->maximum());
            flushEvents();
        }
        snapshot(window, QStringLiteral("about-%1").arg(locale));
        if (scroll != nullptr && scroll->verticalScrollBar()->maximum() != 0) {
            std::cerr << "Default About viewport " << scroll->viewport()->width() << 'x'
                      << scroll->viewport()->height() << ", content height "
                      << scroll->widget()->height() << '\n';
        }
        require(scroll != nullptr && scroll->verticalScrollBar()->maximum() == 0,
                "all About information fits in the default window size");
        window.resize(512, 316);
        sidebar->setCollapsed(true);
        flushEvents();
        require(scroll != nullptr && scroll->horizontalScrollBar()->maximum() == 0,
                "narrow About page fits without horizontal scrolling");
        require(scroll->verticalScrollBar()->maximum() > 0,
                "short windows can scroll to all About content");
        snapshot(window, QStringLiteral("about-%1-compact").arg(locale));
        scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
        flushEvents();
        snapshot(window, QStringLiteral("about-%1-compact-bottom").arg(locale));
        window.resize(900, 640);
        sidebar->setCollapsed(false);
        QCoreApplication::removeTranslator(&translator);
        flushEvents();
    }
    window.hide();
}
} // namespace

int main(int argc, char** argv) {
    QApplication application(argc, argv);
#ifdef Q_OS_WIN
    // Static Qt's offscreen font database does not discover Windows fonts.
    const QDir fonts(qEnvironmentVariable("WINDIR") + QStringLiteral("/Fonts"));
    for (const QString& file : {QStringLiteral("segoeui.ttf"), QStringLiteral("seguisb.ttf"),
                                QStringLiteral("msyh.ttc"), QStringLiteral("msyhbd.ttc")}) {
        if (QFileInfo::exists(fonts.filePath(file))) {
            QFontDatabase::addApplicationFont(fonts.filePath(file));
        }
    }
#endif
    QCoreApplication::setOrganizationName(QStringLiteral("SnowShotTests"));
    QCoreApplication::setApplicationName(QStringLiteral("about_page_tests"));
    QTemporaryDir directory;
    require(directory.isValid(), "isolated About test storage");
    auto& storage = snow_shot::storage::ApplicationStorage::instance();
    require(storage.initialize({directory.path(), directory.path(), 8000}).success,
            "initialize isolated storage");
    styles::ThemeManager::instance().initialize(application);
    if (application.arguments().contains(QStringLiteral("--mixed-dpi-only"))) {
        brandImagesFollowTheScreenWithoutResizing();
        storage.shutdown();
        return 0;
    }
    if (application.arguments().contains(QStringLiteral("--website-links-only"))) {
        projectLinksRemainStableAcrossLanguages();
        storage.shutdown();
        return 0;
    }
    if (application.arguments().contains(QStringLiteral("--tray-icon-color-only"))) {
        traySystemIconColorSettings();
        storage.shutdown();
        return 0;
    }
    if (application.arguments().contains(QStringLiteral("--tray-click-settings-only"))) {
        traySettingsAndFunctionNavigation();
        storage.shutdown();
        return 0;
    }
    versionIsExactSelectableAndCopyable();
    absentVersionDoesNotInventARelease();
    stableVersionsDoNotClaimToBePreviews();
    wrappedVersionAndPreviewBadgeFit();
    projectLinksFitWithoutCards();
    projectLinksAreExplicitAccessibleAndRecoverable();
    traySystemIconColorSettings();
    traySettingsAndFunctionNavigation();
    mainNavigationSearchThemesAndLanguages();
    projectLinksRemainStableAcrossLanguages();
    storage.shutdown();
    return 0;
}
