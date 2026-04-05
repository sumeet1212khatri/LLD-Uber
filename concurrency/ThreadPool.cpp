#include "ThreadPool.h"

#include <utility>

namespace uber {

ThreadPool::ThreadPool(std::size_t threadCount, std::size_t maxQueueSize)
    : stop_(false), maxQueueSize_(maxQueueSize) {
    if (threadCount == 0) threadCount = 4;
    workers_.reserve(threadCount);
    for (std::size_t i = 0; i < threadCount; ++i) {
        workers_.emplace_back([this]() { workerLoop(); });
    }
}

ThreadPool::~ThreadPool() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    condition_.notify_all();
    for (std::thread& w : workers_) {
        if (w.joinable()) w.join();
    }
}

bool ThreadPool::enqueue(std::function<void()> task) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stop_) return false;
        // Backpressure: reject when queue is at capacity.
        if (maxQueueSize_ > 0 && tasks_.size() >= maxQueueSize_) return false;
        tasks_.push(std::move(task));
    }
    condition_.notify_one();
    return true;
}

std::size_t ThreadPool::pendingTasks() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return tasks_.size();
}

void ThreadPool::workerLoop() {
    for (;;) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            condition_.wait(lock, [this]() { return stop_ || !tasks_.empty(); });
            if (stop_ && tasks_.empty()) return;
            task = std::move(tasks_.front());
            tasks_.pop();
        }
        if (task) {
            try { task(); } catch (...) {}
        }
    }
}

}  // namespace uber
