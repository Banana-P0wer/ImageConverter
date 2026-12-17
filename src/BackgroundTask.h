#pragma once

#include <QDialog>
#include <QRunnable>
#include <QThreadPool>

#include <atomic>
#include <exception>
#include <functional>
#include <memory>
#include <utility>

class QLabel;
class QMainWindow;
class QProgressBar;
class QPushButton;

// One serial worker per window. Workers receive value snapshots only. Progress,
// completion, and errors are delivered through the GUI event loop.
class BackgroundTask final : public QDialog {
public:
    using Report = std::function<void(int, int, const QString &)>;

    explicit BackgroundTask(QMainWindow *window);
    ~BackgroundTask() override;
    bool active() const { return bool(current_); }
    bool deferClose();
    void cancel();

    template<class Work, class Finish>
    void start(const QString &caption, Work work, Finish finish, int delayMs = 0)
    {
        if (active()) {
            return;
        }
        auto token = std::make_shared<std::atomic_bool>(false);
        current_ = token;
        begin(caption, delayMs);
        pool_.start(QRunnable::create([this, token, work = std::move(work),
                                      finish = std::move(finish)]() mutable {
            try {
                auto result = work(*token, reporter(token));
                QMetaObject::invokeMethod(this, [this, token, result = std::move(result),
                                               finish = std::move(finish)]() mutable {
                    if (end(token)) {
                        finish(std::move(result), token->load());
                    }
                }, Qt::QueuedConnection);
            } catch (const std::bad_alloc &) {
                fail(token, QStringLiteral("Недостаточно памяти для обработки."));
            } catch (...) {
                fail(token, QStringLiteral("Не удалось завершить обработку изображений."));
            }
        }));
    }

protected:
    void reject() override { cancel(); }

private:
    using Token = std::shared_ptr<std::atomic_bool>;
    void begin(const QString &caption, int delayMs);
    bool end(const Token &token);
    Report reporter(const Token &token);
    void fail(const Token &token, const QString &message);

    QMainWindow *window_;
    QThreadPool pool_;
    Token current_;
    bool closing_ = false;
    QLabel *label_;
    QProgressBar *progress_;
    QPushButton *cancelButton_;
};
