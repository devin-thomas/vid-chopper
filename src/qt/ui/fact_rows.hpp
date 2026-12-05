#pragma once

#include <QFontMetrics>
#include <QGridLayout>
#include <QLabel>
#include <QPainter>
#include <QString>
#include <QWidget>

#include <utility>
#include <vector>

namespace vidchopper {

// A value that may be a long path: drawn with its middle cut out when it does
// not fit, with the whole value in the tooltip and the accessible description.
class ElidedLabel final : public QLabel {
public:
    explicit ElidedLabel(QWidget* parent)
        : QLabel {parent} {
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    }

    auto set_value(const QString& value) -> void {
        value_ = value;
        setToolTip(value);
        setAccessibleDescription(value);
        setText(value);
        update();
    }

    [[nodiscard]] auto value() const -> const QString& {
        return value_;
    }

    [[nodiscard]] auto minimumSizeHint() const -> QSize override {
        return {0, QLabel::minimumSizeHint().height()};
    }

protected:
    void paintEvent(QPaintEvent* event) override {
        static_cast<void>(event);
        auto painter = QPainter {this};
        painter.setPen(palette().color(QPalette::WindowText));
        painter.drawText(
            rect(), Qt::AlignLeft | Qt::AlignVCenter, fontMetrics().elidedText(value_, Qt::ElideMiddle, width()));
    }

private:
    QString value_;
};

// "Path", "Version" and similar: a caption and its value, one row each. The
// whole block is hidden when it has no rows.
class FactRows final : public QWidget {
public:
    explicit FactRows(QWidget* parent)
        : QWidget {parent}
        , grid_ {new QGridLayout {this}} {
        grid_->setContentsMargins(0, 0, 0, 0);
        grid_->setHorizontalSpacing(12);
        grid_->setVerticalSpacing(2);
        grid_->setColumnStretch(1, 1);
    }

    auto set_rows(const std::vector<std::pair<QString, QString>>& rows) -> void {
        while (captions_.size() < rows.size()) {
            const auto row = static_cast<int>(captions_.size());
            auto* caption = new QLabel {this};
            auto* value = new ElidedLabel {this};
            grid_->addWidget(caption, row, 0);
            grid_->addWidget(value, row, 1);
            captions_.push_back(caption);
            values_.push_back(value);
        }
        for (auto index = size_t {0}; index < captions_.size(); ++index) {
            const bool used = index < rows.size();
            captions_[index]->setVisible(used);
            values_[index]->setVisible(used);
            if (used) {
                captions_[index]->setText(rows[index].first);
                values_[index]->set_value(rows[index].second);
                values_[index]->setAccessibleName(rows[index].first);
            }
        }
        setVisible(!rows.empty());
    }

    [[nodiscard]] auto value_at(const size_t index) const -> QString {
        return index < values_.size() && values_[index]->isVisible() ? values_[index]->value() : QString {};
    }

private:
    QGridLayout* grid_ {nullptr};
    std::vector<QLabel*> captions_;
    std::vector<ElidedLabel*> values_;
};

} // namespace vidchopper
