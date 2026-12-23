// SPDX-License-Identifier: GPL-3.0-or-later
#include "snow_shot/app/shelllaunchcoordinator.h"

#include "snow_shot/app/shellimagelaunch.h"

#include <QCoreApplication>
#include <QDir>

#include <cstdlib>
#include <functional>
#include <iostream>

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

using Coordinator = snow_shot::app::ShellLaunchCoordinator;

Coordinator::Request files(const QStringList& paths, bool foreground = false) {
    auto arguments = snow_shot::app::shellImageLaunchArguments(paths);
    if (foreground)
        arguments.append(QStringLiteral("--show-main-window"));
    return Coordinator::parse(arguments);
}

void classificationPreservesLaunchPolicy() {
    const QString image = QDir::temp().filePath(QStringLiteral("image one.PNG"));
    const QString document = QDir::temp().filePath(QStringLiteral("notes.MD"));
    const QString unsupported = QDir::temp().filePath(QStringLiteral("unknown.bin"));
    const auto request = files({image, unsupported, document, image});
    require(request.filesRequested && request.valid && !request.foreground &&
                request.paths == QStringList{image, document, image} &&
                request.unsupportedPaths == QStringList{unsupported},
            "classification preserves ordered repeated supported files and individual errors");
    const auto invalid = Coordinator::parse(
        {QStringLiteral("--edit-with-snow-shot"), image, QStringLiteral("--edit-with-snow-shot")});
    require(invalid.filesRequested && !invalid.valid && invalid.paths.isEmpty() &&
                invalid.unsupportedPaths.isEmpty(),
            "malformed operands reject the whole file request before suffix feedback");
    require(Coordinator::parse({}).foreground &&
                !Coordinator::parse({QStringLiteral("--autostart")}).foreground &&
                Coordinator::parse(
                    {QStringLiteral("--autostart"), QStringLiteral("--show-main-window")})
                    .foreground,
            "ordinary activation, quiet autostart and explicit foreground remain distinct");
}

void prospectiveAdmissionAndReplayOwnDifferentStates() {
    Coordinator coordinator;
    const QStringList batch = {QStringLiteral("--explorer-selection"),
                               QStringLiteral("{be2c0d98-226f-4dd2-b3b7-f57b8ee36c7a}")};
    coordinator.retainStorage(Coordinator::parse(batch));
    require(coordinator.takeStorage().replayArguments() == batch,
            "storage replay preserves the selection token");
    require(coordinator.retainUpdate(Coordinator::parse(batch)).replayArguments() == batch &&
                coordinator.takeUpdate().replayArguments() == batch,
            "deferred replay preserves the selection token");
    require(!Coordinator::parse({batch.first(), QStringLiteral("../file")}).valid,
            "batch IDs must be GUIDs");
    const QString first = QDir::temp().filePath(QStringLiteral("first.png"));
    const QString second = QDir::temp().filePath(QStringLiteral("second.md"));
    const auto firstRequest = files({first});
    const auto secondRequest = files({second}, true);
    static_cast<void>(coordinator.retainUpdate(firstRequest));
    const auto transfer = coordinator.retainUpdate(secondRequest);

    coordinator.retainStorage(files({second}));
    const auto rollback = coordinator.takeUpdate();
    require(transfer.paths == QStringList{first, second} && rollback.paths == transfer.paths &&
                rollback.foreground,
            "cancelled OS handoff transfers every accepted file and foreground intent to replay");
    const auto empty = coordinator.takeUpdate();
    require(empty.paths.isEmpty() && !empty.foreground,
            "rollback can consume an update batch only once");
    static_cast<void>(coordinator.retainUpdate(firstRequest));
    const auto storageReplay = coordinator.takeStorage();
    require(storageReplay.paths == QStringList{second} && !storageReplay.foreground &&
                coordinator.takeStorage().paths.isEmpty() &&
                coordinator.takeUpdate().paths == QStringList{first},
            "reentrant requests form new batches and storage/update ownership stays independent");
    require(Coordinator::parse(rollback.replayArguments()).paths == rollback.paths &&
                Coordinator::parse(rollback.replayArguments()).foreground,
            "normal replay preserves supported paths and activation without private update flags");
}

void classicActionsSurviveDeferredReplay() {
    const auto image = QDir::temp().filePath(QStringLiteral("图片 one.PNG"));
    const auto document = QDir::temp().filePath(QStringLiteral("notes.MD"));
    const auto stitch = QStringLiteral("--explorer-file=stitch_images");
    const auto annotate = QStringLiteral("--explorer-file=pin_to_screen_and_annotate");
    const auto first = Coordinator::parse({stitch, image, stitch, document});
    const auto second = Coordinator::parse({annotate, document});
    const auto text = QDir::temp().filePath(QStringLiteral("notes.TXT"));
    const auto compress = QStringLiteral("--explorer-file=compress_images");
    const auto skipped = Coordinator::parse({compress, text});
    const auto mixed = Coordinator::parse({compress, image, compress, text});
    require(skipped.valid && skipped.filesRequested && !skipped.foreground &&
                skipped.fileArguments.isEmpty() && !mixed.foreground &&
                mixed.fileArguments == QStringList{compress, image},
            "compression silently skips text and only dispatches the selected PNG");
    require(first.valid && first.paths == QStringList{image} &&
                first.unsupportedPaths == QStringList{document} &&
                second.paths == QStringList{document},
            "only pin actions accept document paths");

    Coordinator coordinator;
    coordinator.retainStorage(first);
    coordinator.retainStorage(second);
    coordinator.retainStorage(first);
    const QStringList ordered{stitch, image, annotate, document, stitch, image};
    require(coordinator.takeStorage().replayArguments() == ordered,
            "storage replay preserves the arrival order and repeated actions");

    static_cast<void>(coordinator.retainUpdate(first));
    static_cast<void>(coordinator.retainUpdate(second));
    require(coordinator.retainUpdate(first).replayArguments() == ordered &&
                coordinator.takeUpdate().replayArguments() == ordered,
            "deferred replay preserves classic action IDs and operands exactly");
}


void firstFileCompletionFollowsPresentationOwnership() {
    int completions = 0;
    {
        Coordinator::FirstFileCompletion completion([&] { ++completions; });
    }
    require(completions == 1,
            "invalid or deferred file launch settles the startup continuation on return");
    std::function<void()> presented;
    {
        Coordinator::FirstFileCompletion completion([&] { ++completions; });
        presented = completion.take();
        require(!completion.take(), "presentation is the only owner after continuation transfer");
    }
    require(completions == 1, "background startup waits for actual first-file presentation");
    presented();
    require(completions == 2, "first-file presentation can resume background startup");
}
} // namespace

int main(int argc, char** argv) {
    QCoreApplication application(argc, argv);
    classificationPreservesLaunchPolicy();
    prospectiveAdmissionAndReplayOwnDifferentStates();
    classicActionsSurviveDeferredReplay();
    firstFileCompletionFollowsPresentationOwnership();
    return EXIT_SUCCESS;
}
