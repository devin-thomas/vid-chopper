#include "qt/services/still_loader.hpp"

#include "core/frame_time.hpp"
#include "qt/path_utils.hpp"
#include "services/still_service.hpp"

#include <QMetaObject>
#include <QThread>

#include <algorithm>
#include <mutex>
#include <stop_token>
#include <utility>

namespace vidchopper {

namespace {

constexpr auto picture_width = u32 {720};
constexpr auto thumbnail_width = u32 {160};
constexpr auto thumbnails_at_once = 2;
// How long a run may go on after the cut has moved away from it. Most are done well before this.
constexpr auto patience_ms = 400;
// Four cuts' worth. At 720 pixels wide that is about 150 MB for widescreen video.
constexpr auto pictures_kept = qsizetype {4 * 2 * StillLoader::frames_each_side};

} // namespace

// One open video. Runs hold it, so a run that ends after the video was closed finds no receiver and is ignored.
struct StillLoader::Session {
    Session(StillLoader& loader, VideoMetadata video, const Path& ffmpeg, ProcessExecutor executor)
        : receiver {&loader}
        , metadata {std::move(video)}
        , stills {ffmpeg, std::move(executor)} {
    }

    std::mutex receiver_mutex;
    StillLoader* receiver {nullptr};
    VideoMetadata metadata;
    StillService stills;
    std::stop_source closed;
    std::stop_source pictures;
};

StillLoader::StillLoader(QObject* parent)
    : StillLoader(run_process, parent) {
}

StillLoader::StillLoader(ProcessExecutor executor, QObject* parent)
    : QObject(parent)
    , executor_ {std::move(executor)} {
    patience_.setSingleShot(true);
    patience_.setInterval(patience_ms);
    connect(&patience_, &QTimer::timeout, this, [this]() {
        if (session_ != nullptr && next_center_.has_value()) {
            session_->pictures.request_stop();
        }
    });
}

StillLoader::~StillLoader() {
    close();
}

auto StillLoader::open(const VideoMetadata& metadata, const Path& ffmpeg) -> void {
    close();
    session_ = std::make_shared<Session>(*this, metadata, ffmpeg, executor_);
    const auto video = std::ranges::find_if(metadata.streams,
        [](const StreamMetadata& stream) -> bool { return stream.codec_type == "video" && stream.height > 0; });
    shape_ = video == metadata.streams.end() || video->width == 0
        ? 16.0 / 9.0
        : static_cast<double>(video->width) / static_cast<double>(video->height);
}

auto StillLoader::close() -> void {
    if (session_ != nullptr) {
        session_->closed.request_stop();
        session_->pictures.request_stop();
        const auto lock = std::scoped_lock {session_->receiver_mutex};
        session_->receiver = nullptr;
    }
    session_.reset();
    pictures_.clear();
    picture_order_.clear();
    thumbnails_.clear();
    waiting_thumbnails_.clear();
    next_center_.reset();
    failure_.clear();
    thumbnails_running_ = 0;
    running_center_.reset();
    last_read_cut_.reset();
    patience_.stop();
}

auto StillLoader::last_read_cut() const noexcept -> std::optional<u64> {
    return last_read_cut_;
}

auto StillLoader::picture(const u64 frame) const -> QImage {
    return pictures_.value(frame);
}

auto StillLoader::thumbnail(const u64 frame) const -> QImage {
    return thumbnails_.value(frame);
}

auto StillLoader::picture_shape() const noexcept -> double {
    return shape_;
}

auto StillLoader::failure() const noexcept -> const QString& {
    return failure_;
}

auto StillLoader::request_around(const u64 frame) -> void {
    if (session_ == nullptr) {
        return;
    }
    // Half the reach on either side is enough to keep stepping ahead of the reads.
    constexpr auto needed = frames_each_side / 2;
    const u64 first = frame > needed ? frame - needed : 0;
    const u64 last_frame = frame_at_or_after(session_->metadata.duration_ms, session_->metadata.frame_rate);
    bool complete {true};
    for (auto wanted = first; wanted < frame + needed && wanted < last_frame; ++wanted) {
        complete = complete && pictures_.contains(wanted);
    }
    if (complete) {
        next_center_.reset();
        return;
    }
    if (running_center_.has_value()) {
        const u64 distance = frame > *running_center_ ? frame - *running_center_ : *running_center_ - frame;
        if (distance <= frames_each_side - needed) {
            // What is being read covers this too.
            next_center_.reset();
            return;
        }
        next_center_ = frame;
        if (!patience_.isActive()) {
            session_->pictures.request_stop();
        }
        return;
    }
    start_pictures(frame);
}

auto StillLoader::start_pictures(const u64 frame) -> void {
    next_center_.reset();
    running_center_ = frame;
    session_->pictures = std::stop_source {};
    patience_.start();
    const u64 first = frame > frames_each_side ? frame - frames_each_side : 0;
    run(first, static_cast<u32>(frame + frames_each_side - first), picture_width, true);
}

auto StillLoader::request_thumbnails(const QList<u64>& frames) -> void {
    if (session_ == nullptr) {
        return;
    }
    waiting_thumbnails_.clear();
    for (const u64 frame : frames) {
        if (!thumbnails_.contains(frame) && !waiting_thumbnails_.contains(frame)) {
            waiting_thumbnails_.push_back(frame);
        }
    }
    start_next_thumbnails();
}

auto StillLoader::start_next_thumbnails() -> void {
    while (!running_center_.has_value() && thumbnails_running_ < thumbnails_at_once && !waiting_thumbnails_.isEmpty()) {
        ++thumbnails_running_;
        run(waiting_thumbnails_.takeFirst(), 1, thumbnail_width, false);
    }
}

auto StillLoader::run(const u64 first_frame, const u32 count, const u32 maximum_width, const bool large) -> void {
    const std::shared_ptr<Session> session = session_;
    const auto request = StillRequest {
        .source_path = session->metadata.source_path,
        .start_ms = frame_start_ms(first_frame, session->metadata.frame_rate),
        .count = count,
        .maximum_width = maximum_width,
    };
    const std::stop_token stop = large ? session->pictures.get_token() : session->closed.get_token();
    auto* thread = QThread::create([session, request, stop, large, first_frame]() {
        StillResult result = session->stills.read(request, stop);
        const auto lock = std::scoped_lock {session->receiver_mutex};
        if (session->receiver == nullptr) {
            return;
        }
        static_cast<void>(QMetaObject::invokeMethod(
            session->receiver,
            [session, large, first_frame, result = std::move(result)]() {
                auto* receiver = static_cast<StillLoader*>(nullptr);
                {
                    const auto receiver_lock = std::scoped_lock {session->receiver_mutex};
                    receiver = session->receiver;
                }
                if (receiver == nullptr) {
                    return;
                }
                if (large) {
                    receiver->finish_pictures(first_frame, result);
                } else {
                    receiver->finish_thumbnail(first_frame, result);
                }
            },
            Qt::QueuedConnection));
    });
    QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

auto StillLoader::finish_pictures(const u64 first_frame, const StillResult& result) -> void {
    const std::optional<u64> cut = std::exchange(running_center_, std::nullopt);
    patience_.stop();
    const bool stopped = result.process.state == ProcessExitState::Cancelled;
    // A stopped run still delivers the frames it had finished.
    for (auto index = size_t {0}; index < result.pictures.size(); ++index) {
        const u64 frame = first_frame + index;
        const auto image = QImage::fromData(QByteArray::fromStdString(result.pictures[index]), "BMP");
        if (image.isNull()) {
            continue;
        }
        shape_ = static_cast<double>(image.width()) / static_cast<double>(image.height());
        picture_order_.removeOne(frame);
        picture_order_.push_back(frame);
        pictures_.insert(frame, image);
    }
    while (picture_order_.size() > pictures_kept) {
        pictures_.remove(picture_order_.takeFirst());
    }
    if (cut.has_value() && (pictures_.contains(*cut) || (*cut > 0 && pictures_.contains(*cut - 1)))) {
        last_read_cut_ = cut;
    }
    if (!stopped) {
        failure_ = result.ok() ? QString {} : utf8_to_qstring(result.error_message);
    }
    if (next_center_.has_value()) {
        request_around(*next_center_);
    }
    start_next_thumbnails();
    emit pictures_changed();
}

auto StillLoader::finish_thumbnail(const u64 frame, const StillResult& result) -> void {
    --thumbnails_running_;
    // A failed thumbnail stays empty instead of being asked for again and again.
    thumbnails_.insert(
        frame, result.ok() ? QImage::fromData(QByteArray::fromStdString(result.pictures.front()), "BMP") : QImage {});
    start_next_thumbnails();
    emit thumbnails_changed();
}

} // namespace vidchopper
