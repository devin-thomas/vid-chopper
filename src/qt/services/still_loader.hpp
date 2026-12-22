#pragma once

#include "core/models.hpp"
#include "services/process_runner.hpp"

#include <QHash>
#include <QImage>
#include <QList>
#include <QObject>
#include <QString>
#include <QTimer>

#include <memory>
#include <optional>

namespace vidchopper {

struct StillResult;

// Reads the pictures the cut view and the filmstrip show, off the UI thread, and keeps the recent ones.
//
// Large pictures are read in one run around a cut, so stepping frame by frame does not wait. When the cut moves away
// before a run is done, only the newest place is read next. The run gets a moment to finish first, so a cut that is
// being dragged has pictures following it. Small pictures for the filmstrip are
// read one by one, a few at a time, and wait while a large one is being read.
class StillLoader final : public QObject {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(StillLoader)

public:
    // How many frames before and after a cut one run reads.
    static constexpr auto frames_each_side = u64 {12};

    explicit StillLoader(QObject* parent = nullptr);
    explicit StillLoader(ProcessExecutor executor, QObject* parent = nullptr);
    ~StillLoader() override;

    auto open(const VideoMetadata& metadata, const Path& ffmpeg) -> void;
    auto close() -> void;

    // The picture of a frame, or a null image that arrives later with pictures_changed().
    [[nodiscard]] auto picture(u64 frame) const -> QImage;
    auto request_around(u64 frame) -> void;
    // The cut whose pictures arrived last. They can stand in while the ones for a new place are read.
    [[nodiscard]] auto last_read_cut() const noexcept -> std::optional<u64>;

    [[nodiscard]] auto thumbnail(u64 frame) const -> QImage;
    // Replaces the thumbnails still waiting to be read. Ones that are already here are kept.
    auto request_thumbnails(const QList<u64>& frames) -> void;

    // Width divided by height, from the first picture read; from the video's stated size before that.
    [[nodiscard]] auto picture_shape() const noexcept -> double;
    // Why no picture can be shown, or empty. Editing and exporting work without pictures.
    [[nodiscard]] auto failure() const noexcept -> const QString&;

signals:
    void pictures_changed();
    void thumbnails_changed();

private:
    struct Session;

    auto start_pictures(u64 first_frame) -> void;
    auto start_next_thumbnails() -> void;
    auto run(u64 first_frame, u32 count, u32 maximum_width, bool large) -> void;
    auto finish_pictures(u64 first_frame, const StillResult& result) -> void;
    auto finish_thumbnail(u64 frame, const StillResult& result) -> void;

    ProcessExecutor executor_;
    std::shared_ptr<Session> session_;
    QHash<u64, QImage> pictures_;
    QList<u64> picture_order_;
    QHash<u64, QImage> thumbnails_;
    QList<u64> waiting_thumbnails_;
    // The cut the running read is for, and the one to read next.
    std::optional<u64> running_center_;
    std::optional<u64> next_center_;
    std::optional<u64> last_read_cut_;
    QTimer patience_;
    QString failure_;
    double shape_ {16.0 / 9.0};
    int thumbnails_running_ {0};
};

} // namespace vidchopper
