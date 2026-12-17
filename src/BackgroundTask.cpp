#include "BackgroundTask.h"

#include <QElapsedTimer>
#include <QLabel>
#include <QMainWindow>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

BackgroundTask::BackgroundTask(QMainWindow *window) : QDialog(window), window_(window)
{
    pool_.setMaxThreadCount(1);
    setWindowTitle(QStringLiteral("Обработка"));
    setWindowModality(Qt::WindowModal);
    setMinimumWidth(390);
    auto *layout = new QVBoxLayout(this);
    label_ = new QLabel(this);
    label_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    label_->setTextFormat(Qt::PlainText);
    label_->setWordWrap(true);
    label_->setMinimumHeight(label_->fontMetrics().height() * 3);
    progress_ = new QProgressBar(this);
    cancelButton_ = new QPushButton(QStringLiteral("Отмена"), this);
    cancelButton_->setObjectName(QStringLiteral("cancelTask"));
    layout->addWidget(label_);
    layout->addWidget(progress_);
    layout->addWidget(cancelButton_, 0, Qt::AlignRight);
    connect(cancelButton_, &QPushButton::clicked, this, &BackgroundTask::cancel);
}

BackgroundTask::~BackgroundTask()
{
    if (current_) {
        current_->store(true);
    }
    pool_.clear();
    pool_.waitForDone();
}

void BackgroundTask::begin(const QString &caption, int delayMs)
{
    window_->centralWidget()->setEnabled(false);
    label_->setText(caption);
    progress_->setRange(0, 0);
    progress_->reset();
    cancelButton_->setEnabled(true);
    if (delayMs == 0) {
        show();
    } else {
        QTimer::singleShot(delayMs, this, [this, token = current_] {
            if (token == current_ && !token->load()) {
                show();
            }
        });
    }
}

BackgroundTask::Report BackgroundTask::reporter(const Token &token)
{
    return [this, token, last = QElapsedTimer {}](int value, int total, const QString &text) mutable {
        if (token->load() || (last.isValid() && last.elapsed() < 60 && value != total)) {
            return;
        }
        last.start();
        QMetaObject::invokeMethod(this, [this, token, value, total, text] {
            if (token != current_ || token->load()) {
                return;
            }
            progress_->setRange(0, total);
            progress_->setValue(value);
            QStringList lines = text.split(QLatin1Char('\n'));
            for (auto &line : lines) {
                line = label_->fontMetrics().elidedText(line, Qt::ElideMiddle,
                                                        qMax(330, label_->width() - 8));
            }
            label_->setText(lines.join(QLatin1Char('\n')));
        }, Qt::QueuedConnection);
    };
}

void BackgroundTask::cancel()
{
    if (current_) {
        current_->store(true);
        label_->setText(QStringLiteral("Отмена обработки…"));
        cancelButton_->setEnabled(false);
    }
}

bool BackgroundTask::deferClose()
{
    if (!active()) {
        return false;
    }
    closing_ = true;
    cancel();
    return true;
}

bool BackgroundTask::end(const Token &token)
{
    if (token != current_) {
        return false;
    }
    current_.reset();
    hide();
    window_->centralWidget()->setEnabled(true);
    if (closing_) {
        closing_ = false;
        parentWidget()->close();
        return false;
    }
    return true;
}

void BackgroundTask::fail(const Token &token, const QString &message)
{
    QMetaObject::invokeMethod(this, [this, token, message] {
        if (end(token)) {
            QMessageBox::warning(parentWidget(), QStringLiteral("Ошибка"), message);
        }
    }, Qt::QueuedConnection);
}
