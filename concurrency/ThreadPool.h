#pragma once

#include <condition_variable>
#include <cstddef>
#include <functional>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>

namespace uber {

// Fixed-size thread pool with a bounded task queue.
// enqueue() returns false (backpressure signal) when maxQueueSize is non-zero and the
// queue is full, letting callers record a cancellation instead of blocking indefinitely.
// Workers sleep on a condition variable — no busy-waiting.
class ThreadPool {
public:
    // threadCount: worker threads to spawn.
    // maxQueueSize: max pending tasks before enqueue returns false (0 = unlimited).
    explicit ThreadPool(std::size_t threadCount = 4, std::size_t maxQueueSize = 0);
    ~ThreadPool();

    ThreadPool(const ThreadPool&)            = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    // Enqueue a task.  Returns true if accepted, false if the queue is full (backpressure).
    bool enqueue(std::function<void()> task);

    std::size_t pendingTasks() const;

private:
    void workerLoop();

    std::vector<std::thread>          workers_;
    std::queue<std::function<void()>> tasks_;

    mutable std::mutex      mutex_;
    std::condition_variable condition_;
    bool                    stop_;
    std::size_t             maxQueueSize_; // 0 = unlimited
};

}  // namespace uber
