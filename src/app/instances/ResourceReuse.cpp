#include "app/instances/ResourceReuse.h"
#include "app/system/AsyncTasks.h"
#include "app/system/Config.h"
#include "app/system/Platform.h"

#include <core/base/i18n.hpp>
#include <core/base/json.hpp>
#include <core/installer/resource_index.hpp>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <iterator>
#include <utility>

namespace ResourceReuse {
    namespace {
        namespace blb = b_launcher_base;
        using Clock = std::chrono::steady_clock;
        using Index = blb::install::resource_index;
        enum class Job { Idle, Refresh, Preview, Optimize };

        std::atomic<bool> dirtyMods{false};
        std::atomic<bool> dirtyAssets{false};
        Clock::time_point due = Clock::time_point::max();
        AsyncTasks tasks;
        blb::cancellation_source stop;
        Job current = Job::Idle;
        blb::install::reuse_preview plan;
        I18n::key_id message;
        size_t linked = 0, skipped = 0;

        std::string sizeLabel(uint64_t bytes) {
            constexpr const char* units[] = {"B", "KiB", "MiB", "GiB", "TiB"};
            double value = static_cast<double>(bytes);
            size_t unit = 0;
            while (value >= 1024.0 && unit + 1 < std::size(units)) {
                value /= 1024.0;
                ++unit;
            }
            char text[48];
            std::snprintf(text, sizeof(text), unit == 0 ? "%.0f %s" : "%.1f %s", value, units[unit]);
            return text;
        }

        void failed() {
            current = Job::Idle;
            message = I18n::key("reuse.failed");
        }

        void start(Job job) {
            current = job;
            stop = blb::cancellation_source();
            try {
                tasks.run(
                        [job, token = stop.token(),
                         items = std::exchange(plan, {})](blb::cancellation_token) -> AsyncTasks::Continuation {
                            auto& index = Index::shared();
                            if (job == Job::Optimize) {
                                size_t count = index.optimize(items, token);
                                return [count, total = items.duplicates.size()] {
                                    current = Job::Idle;
                                    linked = count;
                                    skipped = total - count;
                                    message = I18n::key("reuse.done");
                                    due = Clock::now();
                                };
                            }

                            auto cache = Platform::cacheDirectory();
                            if (cache.empty()) cache = Platform::userDirectory() / ".blb-cache";
                            auto result = index.scan(cache / "resources.sqlite", job == Job::Preview, token);
                            return [job, token, result = std::move(result)]() mutable {
                                current = Job::Idle;
                                if (job == Job::Preview && !token.is_cancelled()) {
                                    plan = std::move(result);
                                    if (plan.duplicates.empty()) message = I18n::key("reuse.none");
                                }
                            };
                        },
                        [](const std::string&) { return failed; });
            } catch (const std::exception&) {
                failed();
            }
        }

        void handleChanges() {
            bool mods = dirtyMods.exchange(false);
            bool assets = dirtyAssets.exchange(false);
            if (mods) due = Clock::now() + std::chrono::seconds(1);
            if ((assets || (mods && linkMods())) && (current == Job::Preview || awaitingConfirmation())) {
                cancel();
                message = I18n::key("reuse.changed");
            }
        }
    }

    bool linkMods() {
        return Index::shared().links_enabled();
    }

    void folders(std::vector<std::filesystem::path> roots) {
        auto& index = Index::shared();
        auto previous = index.roots();
        index.configure(std::move(roots), blb::json_bool(Config::data(), "modHardLinks"));
        if (previous == index.roots()) return;
        cancel();
        due = Clock::now();
    }

    void setLinkMods(bool enabled) {
        if (busy() || linkMods() == enabled) return;
        cancel();
        Config::data()["modHardLinks"] = enabled;
        if (!Config::save()) {
            Config::data()["modHardLinks"] = linkMods();
            message = I18n::key("reuse.save_failed");
            return;
        }
        Index::shared().configure(Index::shared().roots(), enabled);
    }

    void modsChanged() {
        dirtyMods = true;
    }

    void assetsChanged() {
        dirtyAssets = true;
    }

    void poll() {
        handleChanges();
        tasks.poll();
        if (!busy() && !awaitingConfirmation() && Clock::now() >= due) {
            due = Clock::time_point::max();
            start(Job::Refresh);
        }
    }

    void shutdown() {
        stop.cancel();
        tasks.stop();
    }

    bool busy() {
        return current != Job::Idle;
    }

    bool awaitingConfirmation() {
        return !plan.duplicates.empty();
    }

    bool canCancel() {
        return awaitingConfirmation() ||
                ((current == Job::Preview || current == Job::Optimize) && !stop.is_cancelled());
    }

    std::string status() {
        if (busy() && stop.is_cancelled()) return std::string(I18n::tr("common.cancelling"));
        if (busy())
            return std::string(
                    I18n::tr(current == Job::Optimize ? I18n::key("reuse.optimizing") : I18n::key("reuse.scanning")));
        if (awaitingConfirmation()) {
            return I18n::trf("reuse.preview", plan.duplicates.size(), sizeLabel(plan.bytes));
        }
        if (message == I18n::key("reuse.done")) return I18n::trf(message, linked, skipped);
        if (message) return std::string(I18n::tr(message));
        return std::string(I18n::tr(linkMods() ? I18n::key("reuse.both") : I18n::key("reuse.assets")));
    }

    std::string actionLabel() {
        return std::string(I18n::tr(awaitingConfirmation() ? I18n::key("reuse.confirm") : I18n::key("reuse.scan")));
    }

    void act() {
        if (busy()) return;
        const bool confirm = awaitingConfirmation();
        handleChanges();
        if (confirm && !awaitingConfirmation()) return;
        message = {};
        start(confirm ? Job::Optimize : Job::Preview);
    }

    void cancel() {
        stop.cancel();
        plan = {};
        message = {};
    }
}
