#pragma once

#include "core/exe_detail.hpp"

#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

namespace mb {

// Reads the inside of one exe. Only looks: nothing is written into another process, its data is not read
// and no extra rights are asked for. A process that refuses is counted as unreadable.
class IExeDetailBackend {
public:
    virtual ~IExeDetailBackend() = default;
    virtual RawDetail sample(const ProcessTarget& target, DetailPart part) = 0;
    virtual void idle() {}   // Nobody is looking: let go of helpers
    virtual void cancel() {} // Called from another thread at shutdown: make sample() return early
    virtual bool simulated() const { return false; }
};

// Reads the part that is on screen every few seconds on its own thread, and nothing at all otherwise.
class ExeDetailTracker {
public:
    explicit ExeDetailTracker(bool force_mock);
    ~ExeDetailTracker();
    ExeDetailTracker(const ExeDetailTracker&) = delete;
    ExeDetailTracker& operator=(const ExeDetailTracker&) = delete;

    void watch(const ProcessTarget& target, DetailPart part); // Every frame; None = the panel is closed
    std::shared_ptr<const ExeDetail> detail() const;          // Of the watched part, never nullptr
    uint64_t samples() const;                                 // How often the OS was asked so far

private:
    void run();

    std::unique_ptr<IExeDetailBackend> backend_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    ProcessTarget target_;
    DetailPart part_ = DetailPart::None;
    uint64_t version_ = 0;
    uint64_t samples_ = 0;
    std::shared_ptr<const ExeDetail> detail_;
    bool stop_ = false;
    std::thread thread_;
};

std::unique_ptr<IExeDetailBackend> create_exe_detail_backend();
std::unique_ptr<IExeDetailBackend> create_mock_exe_detail_backend();

} // namespace mb
