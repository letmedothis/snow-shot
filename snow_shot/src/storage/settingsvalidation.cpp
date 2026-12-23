// SPDX-License-Identifier: GPL-3.0-or-later
#include "snow_shot/storage/settingsvalidation.h"

#include "snow_shot/mouseoperations.h"
#include "snow_shot/shortcuts/shortcutbinding.h"
#include "snow_shot/storage/configurationschema.h"
#include "snow_shot/storage/radialmenusettings.h"
#include "snow_shot/storage/settingsadapters.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QSet>

#include <algorithm>

namespace snow_shot::storage {
namespace {

const auto kTrayMenuKey = QStringLiteral("tray/menu_options");
const auto kGlobalShortcutPrefix = QStringLiteral("global_shortcuts/");
const auto kGlobalMousePrefix = QStringLiteral("global_mouse/");

const auto kLocalLayoutPositions = QStringLiteral("positions");
const auto kLocalLayoutHidden = QStringLiteral("hidden");

bool layoutIds(const QString& key, const QJsonValue& raw, QSet<QString>& ids) {
    const bool radial = key == radialMenuLayoutKey();
    const auto addIds = [&ids, radial](const QJsonValue& list) {
        if (!list.isArray())
            return false;
        for (const auto& item : list.toArray()) {
            if (radial && item.isNull())
                continue;
            if (!item.isString() || item.toString().isEmpty() || ids.contains(item.toString()))
                return false;
            ids.insert(item.toString());
        }
        return true;
    };
    if (radial)
        return raw.toArray().size() == radialMenuCapacity && addIds(raw);
    if (key == kTrayMenuKey)
        return addIds(raw);
    const auto object = raw.toObject();
    const auto positions = object.value(kLocalLayoutPositions);
    if (!positions.isArray() || !addIds(object.value(kLocalLayoutHidden)))
        return false;
    for (const auto& position : positions.toArray()) {
        if (position.toArray().isEmpty() || !addIds(position))
            return false;
    }
    return true;
}

} // namespace

static bool settingsLayout(const QString& key) {
    return key == kTrayMenuKey || key == radialMenuLayoutKey() ||
           key == QStringLiteral("floating_toolbar/layout") ||
           key == QStringLiteral("screenshot_toolbar/layout") ||
           key == QStringLiteral("screenshot_toolbar/action_tools_layout") ||
           key == QStringLiteral("pin_to_screen/action_tools_layout") ||
           key == QStringLiteral("image_editing/action_tools_layout") ||
           key == QStringLiteral("screen_recording/action_tools_layout");
}

bool settingsLayoutComplete(const QString& key, const QJsonValue& raw) {
    if (!settingsLayout(key))
        return true;
    QSet<QString> originalIds;
    QSet<QString> normalizedIds;
    const auto normalized = ConfigurationSchema::normalize(key, raw);
    if (key == radialMenuLayoutKey())
        return normalized.valid && normalized.value == raw;
    return normalized.valid && layoutIds(key, raw, originalIds) &&
           layoutIds(key, normalized.value, normalizedIds) &&
           std::all_of(originalIds.cbegin(), originalIds.cend(),
                       [&normalizedIds](const auto& id) { return normalizedIds.contains(id); });
}

bool settingsShortcutChangesValid(const QMap<QString, QJsonValue>& current,
                                  const QMap<QString, QJsonValue>& changes) {
    if (!mouse::changesValid(current, changes))
        return false;
    QMap<QString, QJsonValue> appChanges;
    QMap<QString, QJsonValue> globalChanges;
    QMap<QString, QJsonValue> mouseChanges;
    for (auto it = changes.cbegin(); it != changes.cend(); ++it) {
        const auto* entry = ConfigurationSchema::entry(it.key());
        if (!entry)
            continue;
        if (it.key().startsWith(kGlobalMousePrefix)) {
            mouseChanges.insert(it.key(), it.value());
        } else if (entry->valueKind == ConfigurationValueKind::ShortcutList) {
            auto& group = it.key().startsWith(kGlobalShortcutPrefix) ? globalChanges : appChanges;
            group.insert(it.key(), it.value());
        }
    }

    if (!appChanges.isEmpty() && !localShortcutChangesValid(current, appChanges))
        return false;

    for (auto it = mouseChanges.cbegin(); it != mouseChanges.cend(); ++it) {
        if (it.value().toObject().isEmpty() || current.value(it.key()) == it.value())
            continue;
        for (auto old = current.lowerBound(kGlobalMousePrefix);
             old != current.cend() && old.key().startsWith(kGlobalMousePrefix); ++old) {
            if (old.key() != it.key() && mouseChanges.value(old.key(), old.value()) == it.value())
                return false;
        }
    }

    for (auto it = globalChanges.cbegin(); it != globalChanges.cend(); ++it) {
        if (current.value(it.key()) == it.value())
            continue;
        const auto bindings = shortcuts::shortcutBindingsFromJson(it.value(), false);
        if (bindings.isEmpty())
            continue;
        for (auto old = current.lowerBound(kGlobalShortcutPrefix);
             old != current.cend() && old.key().startsWith(kGlobalShortcutPrefix); ++old) {
            if (old.key() == it.key() || !ConfigurationSchema::contains(old.key()))
                continue;
            const auto candidate = globalChanges.value(old.key(), old.value());
            const auto otherBindings = shortcuts::shortcutBindingsFromJson(candidate, false);
            for (const auto& binding : bindings) {
                if (std::any_of(otherBindings.cbegin(), otherBindings.cend(),
                                [&binding](const auto& other) {
                                    return shortcuts::bindingsConflict(
                                        binding, other, shortcuts::ShortcutPolicy::Native);
                                }))
                    return false;
            }
        }
    }
    return true;
}

} // namespace snow_shot::storage
