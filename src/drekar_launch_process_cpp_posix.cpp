#include <signal.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <assert.h>
#include "drekar_launch_process_cpp/drekar_launch_process_cpp.h"
#include <condition_variable>
#include <mutex>
#include <thread>
#include <iostream>

namespace drekar_launch_process_cpp
{
namespace detail
{

    // Redirect SIGTERM and SIGINT to a callback. The signal handler only writes a byte to a pipe (write() is
    // async-signal-safe); a watcher thread reads the pipe and runs the callback outside of signal context. Locking a
    // mutex or calling the user's callback in the signal handler itself can deadlock or corrupt state.
    class WaitForExitImpl
    {
    public:

        // Callback function type
        typedef void (*Callback)();
        static int impl_counter;
        static int signal_pipe_write_fd;
        Callback callback = NULL;
        std::condition_variable cv;
        bool exit_received = false;
        std::mutex exit_received_mutex;

        int pipe_fds[2] = {-1, -1};
        bool handlers_installed = false;
        struct sigaction old_sigterm;
        struct sigaction old_sigint;
        std::thread watcher;

        static const char SIGNAL_BYTE = 's';
        static const char QUIT_BYTE = 'q';

        // Constructor
        WaitForExitImpl()
        {
            assert(impl_counter == 0);
            impl_counter++;
        }

        // Install the signal handlers and start the watcher thread, once
        void InstallHandlers()
        {
            std::unique_lock<std::mutex> lck(exit_received_mutex);
            if (handlers_installed)
                return;

            if (pipe(pipe_fds) != 0)
            {
                std::cerr << "drekar_launch_process_cpp: could not create signal pipe" << std::endl;
                return;
            }
            for (int i = 0; i < 2; i++)
                fcntl(pipe_fds[i], F_SETFD, FD_CLOEXEC);
            // The signal handler must never block
            fcntl(pipe_fds[1], F_SETFL, fcntl(pipe_fds[1], F_GETFL) | O_NONBLOCK);
            signal_pipe_write_fd = pipe_fds[1];

            watcher = std::thread([this] { WatcherThread(); });

            struct sigaction sa = {};
            sa.sa_handler = WaitForExitImpl::SignalHandler;
            sigemptyset(&sa.sa_mask);
            sa.sa_flags = SA_RESTART;
            sigaction(SIGTERM, &sa, &old_sigterm);
            sigaction(SIGINT, &sa, &old_sigint);
            handlers_installed = true;
        }

        void SetCallback(Callback callback)
        {
            {
                std::unique_lock<std::mutex> lck(exit_received_mutex);
                this->callback = callback;
            }
            InstallHandlers();
        }

        // Destructor
        ~WaitForExitImpl()
        {
            if (handlers_installed)
            {
                // Restore the previous signal handlers
                sigaction(SIGTERM, &old_sigterm, NULL);
                sigaction(SIGINT, &old_sigint, NULL);
                signal_pipe_write_fd = -1;
                char b = QUIT_BYTE;
                while (write(pipe_fds[1], &b, 1) < 0 && errno == EINTR) {}
                if (watcher.joinable())
                    watcher.join();
            }
            for (int i = 0; i < 2; i++)
            {
                if (pipe_fds[i] >= 0)
                    close(pipe_fds[i]);
            }
            impl_counter--;
        }

        // Signal handler: async-signal-safe
        static void SignalHandler(int signum)
        {
            (void)signum;
            int saved_errno = errno;
            int fd = signal_pipe_write_fd;
            if (fd >= 0)
            {
                char b = SIGNAL_BYTE;
                ssize_t res = write(fd, &b, 1);
                (void)res;
            }
            errno = saved_errno;
        }

        void WatcherThread()
        {
            while (true)
            {
                char b = 0;
                ssize_t res = read(pipe_fds[0], &b, 1);
                if (res < 0 && errno == EINTR)
                    continue;
                if (res <= 0 || b == QUIT_BYTE)
                    return;
                if (b == SIGNAL_BYTE)
                    break;
            }

            Callback c;
            {
                std::unique_lock<std::mutex> lck(exit_received_mutex);
                exit_received = true;
                c = callback;
                cv.notify_all();
            }
            // Called once, from this thread
            if (c != NULL)
                c();
        }

        void wait_exit()
        {
            InstallHandlers();
            std::unique_lock<std::mutex> lck(exit_received_mutex);
            if (!handlers_installed)
                return;
            while (!exit_received)
                cv.wait(lck);
        }

    };

    int WaitForExitImpl::impl_counter = 0;
    int WaitForExitImpl::signal_pipe_write_fd = -1;

}

// Implement WaitForExit

CWaitForExit::CWaitForExit()
{
    impl = new detail::WaitForExitImpl();

}

CWaitForExit::~CWaitForExit()
{
    delete impl;

}

bool CWaitForExit::CallbackWaitForExit(void (*exit_callback)())
{
    impl->SetCallback(exit_callback);
    return impl->handlers_installed;
}

void CWaitForExit::WaitForExit()
{
    impl->wait_exit();
}

}
