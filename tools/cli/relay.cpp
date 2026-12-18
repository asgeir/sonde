/// @file relay.cpp
/// @brief The relay between the application's output and its log file (design 0128).

#include "relay.h"

#include <QtCore/QFile>

#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

#ifdef Q_OS_WIN
#  include <fcntl.h>
#  include <io.h>
#  include <qt_windows.h>
#else
#  include <cerrno>
#  include <csignal>
#  include <unistd.h>
#endif

namespace Sonde::Cli {

namespace {

/// @brief How much one read takes at most.
constexpr qint64 kReadSize = qint64{ 64 } * 1024;

/// @brief Reads from standard input, as it arrives: not stdio's fread(), which waits to fill
///        its buffer (0128, the spike).
qint64 readStandardInput(char *buffer, qint64 size)
{
#ifdef Q_OS_WIN
    return ::_read(0, buffer, static_cast<unsigned int>(size));
#else
    for (;;) {
        const ssize_t n = ::read(0, buffer, static_cast<size_t>(size));
        if (n >= 0 || errno != EINTR)
            return n;
    }
#endif
}

/// @brief Ignores what would stop the relay by accident: a `pkill sonde`, a closed terminal,
///        Ctrl+C. Only SIGKILL, or a crash, ends it before the end of its input.
void ignoreStopSignals()
{
#ifdef Q_OS_WIN
    SetConsoleCtrlHandler(nullptr, TRUE);
#else
    struct sigaction ignore{ };
    ignore.sa_handler = SIG_IGN; // NOLINT(cppcoreguidelines-pro-type-union-access)
    sigemptyset(&ignore.sa_mask);
    for (const int signal : { SIGTERM, SIGINT, SIGHUP })
        sigaction(signal, &ignore, nullptr);
#endif
}

} // namespace

void relay(const std::function<qint64(char *, qint64)> &read,
           const std::function<void(const QByteArray &)> &write, qsizetype limit)
{
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<QByteArray> queue;
    qsizetype held = 0;
    bool ended = false;

    std::thread reader([&] {
        QByteArray buffer(kReadSize, Qt::Uninitialized);
        for (;;) {
            const qint64 n = read(buffer.data(), buffer.size());
            std::unique_lock lock(mutex);
            if (n <= 0) {
                ended = true;
                changed.notify_all();
                return;
            }
            // Past the limit, wait for the writer: the application waits then, rather than
            // lose output (D3). Never with nothing held, so one read always fits.
            changed.wait(lock, [&] { return held == 0 || held + n <= limit; });
            queue.emplace_back(buffer.constData(), n);
            held += n;
            changed.notify_all();
        }
    });

    for (;;) {
        QByteArray chunk;
        {
            std::unique_lock lock(mutex);
            changed.wait(lock, [&] { return !queue.empty() || ended; });
            if (queue.empty())
                break;
            chunk = std::move(queue.front());
            queue.pop_front();
        }
        write(chunk); // outside the lock, so the reader goes on meanwhile
        const std::scoped_lock lock(mutex);
        held -= chunk.size();
        changed.notify_all();
    }
    reader.join();
}

int relayCommand(const QString &file)
{
    ignoreStopSignals();
#ifdef Q_OS_WIN
    ::_setmode(0, _O_BINARY);
#endif
    // `start` emptied it; appended to, unbuffered, so `sonde log` and start's checks see each
    // read as soon as the disk has it (D4). If it can't be opened, the output is still read,
    // and dropped: the application must never wait on it.
    QFile log(file);
    const bool open = log.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Unbuffered);
    relay(readStandardInput, [&log, open](const QByteArray &chunk) {
        if (open)
            static_cast<void>(log.write(chunk));
    });
    return 0;
}

} // namespace Sonde::Cli
