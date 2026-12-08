#include "prx/libSceAgcDriver/Execution/include/Driver/Draw/DrawPipeline.hpp"
#include <array>
#include <atomic>
#include <cstdint>
#include <future>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {

using AgcDriver::DriverDetail::DrawPipeline;
using Range = DrawPipeline::Range;

constexpr std::uint64_t Block = std::uint64_t(1) << 20;
constexpr std::uint64_t Base = std::uint64_t(0x40) << 32;
constexpr std::uint64_t SlotAlias = Block * 4096;

void Require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void QueuedWritesAnswerWhileTheCommitterRuns() {
    auto& pipeline = DrawPipeline::Queue0();
    std::promise<void> release;
    auto released = release.get_future().share();
    std::promise<void> started;
    auto running = started.get_future();
    std::vector<int> order;
    pipeline.Enqueue([&started, released, &order] {
        started.set_value();
        released.wait();
        order.push_back(0);
    }, {{Base, Base + 64}});
    running.wait();
    pipeline.Enqueue([&order] { order.push_back(1); }, {{Base, Base + 64}, {Base + 3 * Block, Base + 3 * Block + 16}});
    pipeline.Enqueue([&order] { order.push_back(2); }, {});

    Require(pipeline.Overlaps(Base + 16, 4), "a read inside a queued write was not reported");
    Require(pipeline.Overlaps(Base + 3 * Block + 8, 4), "a read inside the second item's other write was not reported");
    Require(!pipeline.Overlaps(Base + 128, 4), "a read in a queued write's block but outside the write was reported");
    Require(!pipeline.Overlaps(Base + 5 * Block, 4), "a read in a block no queued write touches was reported");
    Require(!pipeline.Overlaps(Base + SlotAlias + 16, 4), "a read whose block shares a counter slot with a queued write was reported");
    Require(!pipeline.Overlaps(Base + 4 * Block, 4096 * Block), "a wide read past the queued writes was reported");
    Require(pipeline.Overlaps(Base - Block, 4096 * Block), "a wide read across a queued write was not reported");
    const std::array<Range, 2> missing{Range{Base + 5 * Block, Base + 5 * Block + 8}, Range{Base + 128, Base + 256}};
    Require(!pipeline.OverlapsAny(missing), "ranges no queued write touches were reported");
    const std::array<Range, 2> hit{Range{Base + 5 * Block, Base + 5 * Block + 8}, Range{Base + 3 * Block, Base + 3 * Block + 4}};
    Require(pipeline.OverlapsAny(hit), "a range inside a queued write was not reported among others");

    release.set_value();
    pipeline.Drain(DrawPipeline::DrainReason::Submission);
    Require(order == std::vector<int>{0, 1, 2}, "the committer did not run every queued item once, in order");
    Require(!pipeline.Overlaps(Base + 16, 4), "a retired write was still reported");
    Require(!pipeline.OverlapsAny(hit), "retired writes were still reported among ranges");
}

void DuplicateWritesStayQueuedUntilTheLastRetires() {
    auto& pipeline = DrawPipeline::Queue0();
    std::promise<void> first;
    auto firstReleased = first.get_future().share();
    std::promise<void> second;
    auto secondReleased = second.get_future().share();
    std::atomic<int> ran{0};
    pipeline.Enqueue([firstReleased, &ran] {
        firstReleased.wait();
        ran.fetch_add(1);
    }, {{Base, Base + 64}});
    pipeline.Enqueue([secondReleased, &ran] {
        secondReleased.wait();
        ran.fetch_add(1);
    }, {{Base, Base + 64}});
    first.set_value();
    while (ran.load() == 0) std::this_thread::yield();
    Require(pipeline.Overlaps(Base, 4), "a write still queued by a second item was dropped when the first item with it retired");
    second.set_value();
    pipeline.Drain(DrawPipeline::DrainReason::Submission);
    Require(!pipeline.Overlaps(Base, 4), "a write was still reported after both items with it retired");
}

void ManyItemsRunInOrder() {
    auto& pipeline = DrawPipeline::Queue0();
    std::vector<int> order;
    constexpr int Items = 5000;
    for (int index = 0; index < Items; ++index) {
        const auto address = Base + static_cast<std::uint64_t>(index % 64) * Block;
        pipeline.Enqueue([&order, index] { order.push_back(index); }, {{address, address + 256}});
    }
    pipeline.Drain(DrawPipeline::DrainReason::Submission);
    Require(order.size() == Items, "the committer did not run every item");
    for (int index = 0; index < Items; ++index) Require(order[static_cast<std::size_t>(index)] == index, "the committer ran items out of order");
    for (int block = 0; block < 64; ++block) Require(!pipeline.Overlaps(Base + static_cast<std::uint64_t>(block) * Block, 256), "a write of a retired item was still reported");
}

}

int main() {
    try {
        if (DrawPipeline::Depth() == 0) return 77;
        QueuedWritesAnswerWhileTheCommitterRuns();
        DuplicateWritesStayQueuedUntilTheLastRetires();
        ManyItemsRunInOrder();
        std::cout << "draw pipeline queued writes tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
