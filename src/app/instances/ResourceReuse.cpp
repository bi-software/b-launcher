#include "app/instances/ResourceReuse.h"
#include "app/system/Config.h"
#include "app/system/Platform.h"

#include <core/base/i18n.hpp>
#include <core/base/json.hpp>
#include <core/installer/resource_index.hpp>

#include <atomic>
#include <chrono>
#include <future>
#include <utility>

namespace ResourceReuse {
    namespace {
        namespace blb = b_launcher_base;
        using Clock = std::chrono::steady_clock;
        using Index = blb::install::resource_index;
        enum class Job { Refresh, Preview, Optimize };
        struct Result {
            blb::install::reuse_preview preview;
            size_t linked = 0, skipped = 0;
        };

        std::atomic<bool> dirty{false};
        Clock::time_point due = Clock::time_point::max();
        std::future<Result> worker;
        blb::cancellation_source stop;
        Job current = Job::Refresh;
        blb::install::reuse_preview plan;
        std::string message;

        void start(Job job) {
            current = job;
            stop = blb::cancellation_source();
            // Use one database for every game directory registered in this launcher.
            auto cache = Platform::cacheDirectory();
            if (cache.empty()) cache = Platform::userDirectory() / ".blb-cache";
            worker = std::async(std::launch::async,
                    [job, db = cache / "resources.sqlite", token = stop.token(), items = std::exchange(plan, {})] {
                        Result out;
                        if (job == Job::Optimize) {
                            out.linked = Index::shared().optimize(items, token);
                            out.skipped = items.duplicates.size() - out.linked;
                        } else {
                            out.preview = Index::shared().scan(db, job == Job::Preview, token);
                        }
                        return out;
                    });
        }
    }

    bool linkMods() {
        return Index::shared().links_enabled();
    }

    void folders(std::vector<std::filesystem::path> roots) {
        auto previous = Index::shared().roots();
        Index::shared().configure(std::move(roots), blb::json_bool(Config::data(), "modHardLinks"));
        if (previous != Index::shared().roots()) cancel();
        due = Clock::now();
    }

    void setLinkMods(bool enabled) {
        if (busy()) return;
        cancel();
        Config::data()["modHardLinks"] = enabled;
        Config::save();
        Index::shared().configure(Index::shared().roots(), enabled);
    }

    void changed() {
        dirty = true;
    }

    void poll() {
        if (dirty.exchange(false)) {
            // A previous preview describes a different set of files.
            if (awaitingConfirmation()) cancel();
            due = Clock::now() + std::chrono::seconds(1);
        }
        if (worker.valid() && worker.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try {
                auto result = worker.get();
                if (!stop.is_cancelled()) {
                    if (current == Job::Preview) {
                        plan = std::move(result.preview);
                        if (plan.duplicates.empty()) message = I18n::tr("reuse.none");
                    } else if (current == Job::Optimize) {
                        message = I18n::trf("reuse.done", result.linked, result.skipped);
                        due = Clock::now();
                    }
                }
            } catch (const std::exception&) {
                message = I18n::tr("reuse.failed");
            }
        }
        if (!worker.valid() && !awaitingConfirmation() && Clock::now() >= due) {
            due = Clock::time_point::max();
            start(Job::Refresh);
        }
    }

    void shutdown() {
        stop.cancel();
        if (worker.valid()) worker.wait();
    }

    bool busy() {
        return worker.valid();
    }

    bool awaitingConfirmation() {
        return !plan.duplicates.empty();
    }

    std::string status() {
        if (busy()) return std::string(I18n::tr(current == Job::Optimize ? I18n::key("reuse.optimizing")
                                                                       : I18n::key("reuse.scanning")));
        if (awaitingConfirmation()) {
            return I18n::trf("reuse.preview", plan.duplicates.size(), (plan.bytes + 1023) / 1024);
        }
        if (!message.empty()) return message;
        return std::string(I18n::tr(linkMods() ? I18n::key("reuse.both") : I18n::key("reuse.assets")));
    }

    std::string actionLabel() {
        return std::string(I18n::tr(awaitingConfirmation() ? I18n::key("reuse.confirm") : I18n::key("reuse.scan")));
    }

    void act() {
        if (busy()) return;
        message.clear();
        start(awaitingConfirmation() ? Job::Optimize : Job::Preview);
    }

    void cancel() {
        stop.cancel();
        plan = {};
        message.clear();
    }
}
