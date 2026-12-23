#include "snow_shot/app/edition.h"
#include "snow_shot/presentation/components/aboutpagewidget.h"

#include "brandwordmark_p.h"
#include "snow_shot/presentation/components/pagecontainerwidget.h"
#include "snow_shot/presentation/styles/mainwindowcomponenttoken.h"
#include "snow_shot/presentation/styles/thememanager.h"

#include "antd_icons.h"
#include "icon_renderer.h"
#include "widgets/button.h"
#include "widgets/divider.h"
#include "theme/theme.h"
#include "widgets/scroll_area.h"

#include <QAbstractButton>
#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QRegularExpression>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace {
namespace styles = snow_shot::presentation::styles;
namespace custom = snow_shot::presentation::icons::custom;
namespace outlined = adqt::icons::antd::outlined;
using adqt::widgets::AdButton;
using adqt::widgets::AdDivider;

// Link palettes are derived from an opaque seed, while the text tokens use alpha.
QColor linkColor(const QColor& text, const QColor& surface) {
    const float alpha = text.alphaF();
    return QColor::fromRgbF(std::lerp(surface.redF(), text.redF(), alpha),
                            std::lerp(surface.greenF(), text.greenF(), alpha),
                            std::lerp(surface.blueF(), text.blueF(), alpha));
}

QLabel* aboutLabel(const QString& objectName, QWidget* parent) {
    auto* label = new QLabel(parent);
    label->setObjectName(objectName);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setMinimumWidth(0);
    label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    return label;
}

void styleAboutLabel(QLabel* label, int pixelSize, QFont::Weight weight, const QColor& color) {
    QFont font = label->font();
    font.setPixelSize(pixelSize);
    font.setWeight(weight);
    label->setFont(font);
    label->setForegroundRole(QPalette::WindowText);
    QPalette palette = label->palette();
    palette.setColor(QPalette::WindowText, color);
    label->setPalette(palette);
}

int fitVersionLabel(QLabel* label, int availableWidth, int pixelSize) {
    const auto margins = label->contentsMargins();
    const int width = qMax(1, availableWidth);
    const int padding = margins.left() + margins.right();
    const int textWidth = qMax(1, width - padding);
    const auto text = label->text();
    auto font = label->font();
    font.setPixelSize(pixelSize);
    const int naturalWidth = QFontMetrics(font).size(Qt::TextSingleLine, text).width();
    const bool wrap = naturalWidth > textWidth;
    // QLabel wraps at word boundaries. Only shrink if a single word still overflows.
    const QRect bounds(0, 0, textWidth, QWIDGETSIZE_MAX);
    while (wrap && font.pixelSize() > 1) {
        const int required =
            QFontMetrics(font).boundingRect(bounds, Qt::TextWordWrap, text).width();
        if (required <= textWidth) {
            break;
        }
        font.setPixelSize(qMax(1, font.pixelSize() * textWidth / required));
    }
    if (font != label->font()) {
        label->setFont(font);
    }
    label->setWordWrap(wrap);
    // The centered layouts can otherwise cap a wrapped label at its single-line size hint.
    label->setMinimumSize(wrap ? QSize(width, label->heightForWidth(width)) : QSize(0, 0));
    return naturalWidth + padding;
}

QPixmap aboutIcon(const adqt::icons::IconRef& icon, const QSize& size, const QWidget* widget,
                  const QColor& color = {}) {
    adqt::icons::IconRenderRequest request;
    request.logicalSize = size;
    request.devicePixelRatio = widget->devicePixelRatioF();
    const auto colored =
        color.isValid() ? icon.withColors(adqt::icons::IconColors::primary(color)) : icon;
    return adqt::icons::renderIconPixmap(colored, request);
}

AdButton* aboutButton(QWidget* parent, const QString& name, AdButton::ButtonStyle style) {
    auto* button = new AdButton(parent);
    button->setObjectName(name);
    button->setButtonStyle(style);
    button->setFocusPolicy(Qt::StrongFocus);
    button->setSizeClass(AdButton::SizeClass::Small);
    button->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    return button;
}

void setLinkTitle(AdButton* button, const QString& title) {
    button->setText(title);
    button->setAccessibleName(title);
}

QUrl aboutProjectUrl(const QString& suffix) {
    QUrl url(QStringLiteral(SNOW_SHOT_PROJECT_URL));
    QString path = url.path();
    while (path.endsWith(QLatin1Char('/'))) {
        path.chop(1);
    }
    url.setPath(path + suffix);
    return url;
}
} // namespace

struct AboutPageWidget::Ui {
    styles::ThemeColorScheme scheme;
    qreal backgroundOpacity = 1.0;
    PageContainerWidget* container = nullptr;
    QVBoxLayout* brandLayout = nullptr;
    QLabel* logo = nullptr;
    QGraphicsDropShadowEffect* logoShadow = nullptr;
    QLabel* productName = nullptr;
    QBoxLayout* versionLayout = nullptr;
    QHBoxLayout* versionNumber = nullptr;
    QLabel* versionPrefix = nullptr;
    QLabel* versionValue = nullptr;
    QLabel* previewBadge = nullptr;
    AdDivider* versionDivider = nullptr;
    AdButton* releaseNotes = nullptr;
    AdButton* copyButton = nullptr;
    AdButton* notices = nullptr;
    AdButton* licenseLink = nullptr;
    QTimer* copyFeedbackTimer = nullptr;
    QGridLayout* resourceLayout = nullptr;
    std::array<AdButton*, 4> resources{};
    QLabel* linkError = nullptr;
    QBoxLayout* legalLayout = nullptr;
    QLabel* license = nullptr;
    int resourceColumns = 0;
};

AboutPageWidget::AboutPageWidget(QWidget* parent, UrlOpener urlOpener)
    : QWidget(parent), m_version(QCoreApplication::applicationVersion()),
      m_urlOpener(urlOpener ? std::move(urlOpener) : QDesktopServices::openUrl),
      m_ui(std::make_unique<Ui>()) {
    setObjectName(QStringLiteral("aboutPage"));
    const auto& themeManager = styles::ThemeManager::instance();
    m_ui->scheme = themeManager.themeColorScheme();
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    m_ui->container = new PageContainerWidget(m_ui->scheme.metricAlias, this);
    root->addWidget(m_ui->container);
    auto* content = m_ui->container->contentWidget();
    auto* layout = m_ui->container->contentLayout();
    layout->setSpacing(0);
    layout->addStretch(1);
    m_ui->brandLayout = new QVBoxLayout;
    layout->addLayout(m_ui->brandLayout);
    m_ui->logo = new QLabel(content);
    m_ui->logo->setObjectName(QStringLiteral("aboutLogo"));
    m_ui->logoShadow = new QGraphicsDropShadowEffect(m_ui->logo);
    m_ui->logo->setGraphicsEffect(m_ui->logoShadow);
    m_ui->brandLayout->addWidget(m_ui->logo, 0, Qt::AlignHCenter);
    m_ui->productName = new QLabel(content);
    m_ui->productName->setObjectName(QStringLiteral("aboutProductName"));
    m_ui->productName->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    m_ui->productName->setAlignment(Qt::AlignCenter);
    m_ui->brandLayout->addWidget(m_ui->productName);

    m_ui->versionLayout = new QBoxLayout(QBoxLayout::LeftToRight);
    m_ui->versionLayout->setAlignment(Qt::AlignCenter);
    m_ui->versionNumber = new QHBoxLayout;
    m_ui->versionNumber->setAlignment(Qt::AlignCenter);
    m_ui->versionPrefix = new QLabel(content);
    m_ui->versionPrefix->setObjectName(QStringLiteral("aboutVersionPrefix"));
    m_ui->versionPrefix->setTextFormat(Qt::PlainText);
    m_ui->versionNumber->addWidget(m_ui->versionPrefix);
    m_ui->versionValue = aboutLabel(QStringLiteral("aboutVersionValue"), content);
    m_ui->versionValue->setAlignment(Qt::AlignCenter);
    m_ui->versionValue->setTextInteractionFlags(Qt::TextSelectableByMouse |
                                                Qt::TextSelectableByKeyboard);
    m_ui->versionValue->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
    m_ui->versionNumber->addWidget(m_ui->versionValue);
    m_ui->copyButton =
        aboutButton(content, QStringLiteral("aboutCopyVersion"), AdButton::ButtonStyle::Text);
    m_ui->versionNumber->addWidget(m_ui->copyButton);
    m_ui->versionLayout->addLayout(m_ui->versionNumber);
    m_ui->previewBadge = aboutLabel(QStringLiteral("aboutPreviewBadge"), content);
    m_ui->previewBadge->setAlignment(Qt::AlignCenter);
    m_ui->previewBadge->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Maximum);
    m_ui->versionLayout->addWidget(m_ui->previewBadge, 0, Qt::AlignCenter);
    m_ui->versionDivider = new AdDivider(content);
    m_ui->versionDivider->setOrientation(AdDivider::Orientation::Vertical);
    m_ui->versionLayout->addWidget(m_ui->versionDivider, 0, Qt::AlignCenter);
    m_ui->releaseNotes =
        aboutButton(content, QStringLiteral("aboutReleaseNotes"), AdButton::ButtonStyle::Link);
    m_ui->releaseNotes->setContentPaddingEnabled(false);
    m_ui->versionLayout->addWidget(m_ui->releaseNotes, 0, Qt::AlignCenter);
    layout->addLayout(m_ui->versionLayout);

    m_ui->resourceLayout = new QGridLayout;
    m_ui->resourceLayout->setAlignment(Qt::AlignVCenter);
    const auto resource = [this, content](const QString& name, const adqt::icons::IconRef& icon) {
        auto* button = aboutButton(content, name, AdButton::ButtonStyle::Link);
        button->setContentPaddingEnabled(false);
        button->setIconRef(icon);
        button->installEventFilter(this);
        return button;
    };
    m_ui->resources = {resource(QStringLiteral("aboutDownloads"), outlined::Download()),
                       resource(QStringLiteral("aboutSourceCode"), outlined::Github()),
                       resource(QStringLiteral("aboutFeedback"), outlined::Comment()),
                       resource(QStringLiteral("aboutGuide"), outlined::Global())};
    layout->addLayout(m_ui->resourceLayout);
    m_ui->linkError = aboutLabel(QStringLiteral("aboutLinkError"), content);
    m_ui->linkError->setAlignment(Qt::AlignCenter);
    m_ui->linkError->setTextInteractionFlags(Qt::TextSelectableByMouse |
                                             Qt::TextSelectableByKeyboard);
    m_ui->linkError->hide();
    layout->addWidget(m_ui->linkError);
    layout->addStretch(1);

    m_ui->legalLayout = new QBoxLayout(QBoxLayout::LeftToRight);
    m_ui->legalLayout->setAlignment(Qt::AlignCenter);
    m_ui->licenseLink =
        aboutButton(content, QStringLiteral("aboutLicenseLink"), AdButton::ButtonStyle::Link);
    m_ui->notices =
        aboutButton(content, QStringLiteral("aboutNotices"), AdButton::ButtonStyle::Link);
    for (auto* button : {m_ui->licenseLink, m_ui->notices}) {
        button->setContentPaddingEnabled(false);
        button->installEventFilter(this);
        m_ui->legalLayout->addWidget(button, 0, Qt::AlignCenter);
    }
    layout->addLayout(m_ui->legalLayout);
    m_ui->license = aboutLabel(QStringLiteral("aboutLicense"), content);
    m_ui->license->setAlignment(Qt::AlignCenter);
    layout->addWidget(m_ui->license);

    m_ui->copyFeedbackTimer = new QTimer(this);
    m_ui->copyFeedbackTimer->setObjectName(QStringLiteral("aboutCopyFeedbackTimer"));
    m_ui->copyFeedbackTimer->setSingleShot(true);
    m_ui->copyFeedbackTimer->setInterval(2000);
    connect(m_ui->copyButton, &AdButton::clicked, this, [this]() {
        if (!m_version.trimmed().isEmpty()) {
            QApplication::clipboard()->setText(m_version);
            m_ui->copyFeedbackTimer->start();
            refreshCopyButton();
        }
    });
    connect(m_ui->copyFeedbackTimer, &QTimer::timeout, this, &AboutPageWidget::refreshCopyButton);
    const auto bindLink = [this](AdButton* button, const QString& path) {
        const auto url = aboutProjectUrl(path);
        button->setToolTip(url.toDisplayString());
        connect(button, &QAbstractButton::clicked, this, [this, url] { openProjectLink(url); });
    };
    bindLink(m_ui->releaseNotes, QStringLiteral("/blob/main/CHANGELOG.md"));
    bindLink(m_ui->resources[0], QStringLiteral("/actions/workflows/windows.yml"));
    bindLink(m_ui->resources[1], {});
    bindLink(m_ui->resources[2], QStringLiteral("/issues"));
    bindLink(m_ui->resources[3], QStringLiteral("/blob/main/README.md"));
    bindLink(m_ui->notices, QStringLiteral("/blob/main/snow_shot/THIRD_PARTY_NOTICES.md"));
    bindLink(m_ui->licenseLink, QStringLiteral("/blob/main/LICENSE.md"));
    connect(&themeManager, &styles::ThemeManager::themeChanged, this, &AboutPageWidget::applyTheme);
    connect(&adqt::theme::ThemeManager::instance(), &adqt::theme::ThemeManager::themeChanged, this,
            [this] { updateSkinBackgrounds(); });
    applyTheme(m_ui->scheme);
    m_ui->container->scrollArea()->viewport()->installEventFilter(this);
}

AboutPageWidget::~AboutPageWidget() {
    m_ui->container->scrollArea()->viewport()->removeEventFilter(this);
}

void AboutPageWidget::applyTheme(const styles::ThemeColorScheme& scheme) {
    m_ui->scheme = scheme;
    m_ui->backgroundOpacity = styles::mainWindowBackgroundOpacity(this);
    const auto& metric = scheme.metricAlias;
    const auto& colors = scheme.map;
    const int logoSize = 2 * metric.controlHeightLG;
    m_ui->logo->setFixedSize(logoSize, logoSize);
    m_ui->logo->setPixmap(aboutIcon(custom::app::ApplicationIcon(), m_ui->logo->size(), this));
    m_ui->logoShadow->setOffset(0, metric.paddingXXS * devicePixelRatioF());
    m_ui->logoShadow->setBlurRadius(metric.padding * devicePixelRatioF());
    m_ui->logoShadow->setColor(QColor(48, 36, 83, 24));
    m_ui->brandLayout->setSpacing(metric.padding);
    m_ui->brandLayout->setContentsMargins(0, metric.paddingLG, 0, metric.paddingXS);
    for (auto* label : {m_ui->versionPrefix, m_ui->versionValue}) {
        styleAboutLabel(label, metric.fontSize, QFont::Normal, colors.colorTextSecondary);
    }
    styleAboutLabel(m_ui->previewBadge, metric.fontSizeSM, QFont::Normal, colors.colorPrimary);
    const QSize iconSize(metric.fontSize, metric.fontSize);
    m_ui->copyButton->setIconSize(iconSize);
    m_ui->versionNumber->setSpacing(metric.paddingXXS);
    m_ui->versionLayout->setSpacing(metric.paddingXXS);
    m_ui->versionLayout->setContentsMargins(0, 0, 0, metric.paddingXL);
    m_ui->versionDivider->setFixedHeight(metric.fontSizeSM);
    AdDivider::ComponentTokens divider;
    divider.colors.splitColor = colors.colorSplit;
    m_ui->versionDivider->setComponentTokens(divider);
    auto& theme = adqt::theme::ThemeManager::instance();
    adqt::theme::ThemeOverride mutedLink;
    mutedLink.link = linkColor(colors.colorTextSecondary, colors.colorBgContainer);
    for (auto* button : m_ui->resources) {
        theme.setScopeOverride(button, mutedLink);
        button->setMinimumHeight(metric.controlHeight);
        button->setIconSize(iconSize);
    }
    m_ui->resourceLayout->setHorizontalSpacing(metric.paddingMD);
    m_ui->resourceLayout->setVerticalSpacing(metric.paddingXXS);
    m_ui->linkError->setContentsMargins(0, metric.paddingXS, 0, 0);
    styleAboutLabel(m_ui->linkError, metric.fontSizeSM, QFont::Normal, colors.colorErrorText);
    m_ui->legalLayout->setContentsMargins(0, metric.paddingLG, 0, metric.paddingXXS);
    mutedLink.fontSize = metric.fontSizeSM;
    mutedLink.link = linkColor(colors.colorTextTertiary, colors.colorBgContainer);
    for (auto* button : {m_ui->licenseLink, m_ui->notices}) {
        theme.setScopeOverride(button, mutedLink);
    }
    styleAboutLabel(m_ui->license, metric.fontSizeSM, QFont::Normal, colors.colorTextTertiary);
    updateBackgroundStyles();
    retranslateUi();
}

void AboutPageWidget::updateSkinBackgrounds() {
    const qreal opacity = styles::mainWindowBackgroundOpacity(this);
    if (m_ui->backgroundOpacity == opacity) {
        return;
    }
    m_ui->backgroundOpacity = opacity;
    updateBackgroundStyles();
}

void AboutPageWidget::updateBackgroundStyles() {
    const auto& scheme = m_ui->scheme;
    const auto& metric = scheme.metricAlias;
    const auto& colors = scheme.map;
    m_ui->previewBadge->setStyleSheet(
        QStringLiteral("background-color: %1; border-radius: %2px; padding: %3px %4px;")
            .arg(styles::mainWindowBackgroundColor(m_ui->previewBadge, colors.colorPrimaryBg)
                     .name(QColor::HexArgb))
            .arg(metric.borderRadiusSM)
            .arg(metric.lineWidth)
            .arg(metric.paddingXS));
}

void AboutPageWidget::retranslateUi() {
    const bool hasVersion = !m_version.trimmed().isEmpty();
    setAccessibleName(snow_shot::app::edition::isMini
                          ? tr("About %1").arg(snow_shot::app::edition::productName())
                          : tr("About Snow Shot"));
    m_ui->productName->setAccessibleName(snow_shot::app::edition::productName());
    m_ui->logo->setAccessibleName(snow_shot::app::edition::isMini
                                      ? tr("%1 logo").arg(snow_shot::app::edition::productName())
                                      : tr("Snow Shot logo"));
    m_ui->versionPrefix->setText(tr("Version"));
    m_ui->versionValue->setText(hasVersion ? m_version : tr("Unavailable"));
    m_ui->versionValue->setAccessibleName(
        tr("Current version: %1").arg(m_ui->versionValue->text()));
    m_ui->previewBadge->setText(tr("Preview"));
    static const QRegularExpression prerelease(
        QStringLiteral("^\\d+\\.\\d+\\.\\d+-[^+]+(?:\\+.*)?$"));
    m_ui->previewBadge->setVisible(prerelease.match(m_version).hasMatch());
    m_ui->copyButton->setEnabled(hasVersion);
    refreshCopyButton();
    setLinkTitle(m_ui->releaseNotes, tr("Changelog"));
    setLinkTitle(m_ui->resources[0], tr("Downloads"));
    setLinkTitle(m_ui->resources[1], tr("GitHub"));
    setLinkTitle(m_ui->resources[2], tr("Feedback"));
    setLinkTitle(m_ui->resources[3], tr("User guide"));
    setLinkTitle(m_ui->notices, tr("Third-party notices"));
    setLinkTitle(m_ui->licenseLink, tr("License"));
    m_ui->license->setText(tr("%1 · %2").arg(
        tr("Copyright © %1 %2").arg(QStringLiteral("2025–2026"), QStringLiteral("mg-chao")),
        tr("GNU General Public License v3.0 or later")));
    m_ui->license->setToolTip(
        tr("Free and open-source software. Distributed without any warranty"));
    m_ui->license->setAccessibleDescription(m_ui->license->toolTip());
    refreshLinkError();
    updateLayout();
}

void AboutPageWidget::refreshCopyButton() {
    const bool copied = m_ui->copyFeedbackTimer->isActive();
    m_ui->copyButton->setAccessibleName(copied ? tr("Copied") : tr("Copy version number"));
    m_ui->copyButton->setToolTip(copied ? tr("Copied")
                                        : tr("Copy the version number to the clipboard"));
    m_ui->copyButton->setIconRef(copied ? outlined::Check() : outlined::Copy());
    m_ui->copyButton->setAccentRole(copied ? AdButton::AccentRole::Success
                                           : AdButton::AccentRole::Neutral);
}

void AboutPageWidget::refreshLinkError() {
    m_ui->linkError->setText(m_failedUrl.isEmpty()
                                 ? QString()
                                 : tr("Could not open the link. Open %1 in your browser")
                                       .arg(m_failedUrl.toDisplayString()));
    m_ui->linkError->setVisible(!m_failedUrl.isEmpty());
}

void AboutPageWidget::updateLayout() {
    const auto& metric = m_ui->scheme.metricAlias;
    auto* content = m_ui->container->contentWidget();
    auto* viewport = m_ui->container->scrollArea()->viewport();
    // The scroll area normally fits the content to its natural height. Give the stretches
    // spare room to center the page when it fits, and let it scroll on short windows.
    content->setMinimumHeight(viewport->height());
    const int margin = qMax(metric.padding, (viewport->width() - 40 * metric.fontSize) / 2);
    m_ui->container->contentLayout()->setContentsMargins(margin, 0, margin, metric.paddingLG);
    const int width = viewport->width() - 2 * margin;

    // Measure both possible rows using the translated button labels.
    const int gap = m_ui->resourceLayout->horizontalSpacing();
    int rowWidth = 3 * gap;
    int pairWidth = gap;
    for (size_t i = 0; i < 4; ++i) {
        const int buttonWidth = m_ui->resources[i]->sizeHint().width();
        rowWidth += buttonWidth;
        if (i < 2) {
            pairWidth += qMax(buttonWidth, m_ui->resources[i + 2]->sizeHint().width());
        }
    }
    // Keep the strip and resource links aligned, allowing space for longer translations.
    const int sideMargin = qMax(0, (width - qMax(32 * metric.fontSize, rowWidth)) / 2);
    const int stripWidth = width - 2 * sideMargin;
    m_ui->resourceLayout->setContentsMargins(sideMargin, 0, sideMargin, 0);

    namespace icons = snow_shot::presentation::icons;
    const int wordmarkHeight =
        qBound(1, qFloor(width / icons::kWordmarkAspectRatio), metric.fontSizeHeading3);
    m_ui->productName->setPixmap(icons::renderBrandWordmark(
        wordmarkHeight, m_ui->scheme.map.colorText, devicePixelRatioF()));

    const int copyWidth = m_ui->copyButton->sizeHint().width() + m_ui->versionNumber->spacing();
    const int numberWidth =
        fitVersionLabel(m_ui->versionValue, width - copyWidth, metric.fontSize) + copyWidth;
    const int badgeWidth = m_ui->previewBadge->isHidden()
                               ? 0
                               : fitVersionLabel(m_ui->previewBadge, width, metric.fontSizeSM);
    const int versionWidth = numberWidth + badgeWidth + m_ui->releaseNotes->sizeHint().width() +
                             m_ui->versionDivider->sizeHint().width() +
                             3 * m_ui->versionLayout->spacing();
    const int prefixWidth =
        m_ui->versionPrefix->sizeHint().width() + m_ui->versionNumber->spacing();
    m_ui->versionPrefix->setVisible(!m_version.trimmed().isEmpty() &&
                                    versionWidth + prefixWidth <= width);
    m_ui->versionDivider->setVisible(versionWidth <= width);
    m_ui->versionLayout->setDirection(versionWidth <= width ? QBoxLayout::LeftToRight
                                                            : QBoxLayout::TopToBottom);
    const int columns = rowWidth <= stripWidth ? 4 : pairWidth <= stripWidth ? 2 : 1;
    if (m_ui->resourceColumns != columns) {
        for (auto* resource : m_ui->resources) {
            m_ui->resourceLayout->removeWidget(resource);
        }
        for (int i = 0; i < 4; ++i) {
            m_ui->resourceLayout->addWidget(m_ui->resources[static_cast<size_t>(i)], i / columns,
                                            i % columns, Qt::AlignCenter);
        }
        m_ui->resourceColumns = columns;
    }

    const int policyWidth = m_ui->licenseLink->sizeHint().width() +
                            m_ui->notices->sizeHint().width() + metric.padding;
    m_ui->legalLayout->setDirection(policyWidth <= width ? QBoxLayout::LeftToRight
                                                          : QBoxLayout::TopToBottom);
    m_ui->legalLayout->setSpacing(policyWidth <= width ? metric.padding : metric.paddingXXS);
}

void AboutPageWidget::openProjectLink(const QUrl& url) {
    m_failedUrl = m_urlOpener(url) ? QUrl() : url;
    refreshLinkError();
    if (!m_failedUrl.isEmpty()) {
        // Let the newly visible error take its place in the responsive layout before scrolling.
        QTimer::singleShot(0, this, [this]() {
            if (!m_failedUrl.isEmpty()) {
                m_ui->container->scrollArea()->ensureWidgetVisible(m_ui->linkError);
            }
        });
    }
}

bool AboutPageWidget::event(QEvent* event) {
    if (m_ui && event->type() == QEvent::LanguageChange) {
        retranslateUi();
    } else if (m_ui && event->type() == QEvent::DevicePixelRatioChange) {
        applyTheme(m_ui->scheme);
    }
    return QWidget::event(event);
}

bool AboutPageWidget::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::Resize && watched == m_ui->container->scrollArea()->viewport()) {
        updateLayout();
    } else if (event->type() == QEvent::Enter || event->type() == QEvent::Leave) {
        if (auto* link = qobject_cast<AdButton*>(watched)) {
            link->setAccentRole(event->type() == QEvent::Enter ? AdButton::AccentRole::Primary
                                                               : AdButton::AccentRole::Neutral);
        }
    }
    return QWidget::eventFilter(watched, event);
}
