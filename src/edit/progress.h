//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#pragma once

#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>

/// The progress of a job, which several threads may report at once, and a flag that cancels the job.
/**
        AtomicProgress p(true);
        p.set_num_steps(10);
        for (int i = 0; i < 10; ++i, ++p) { ... }

    A share of a job is another instance with the same state, which reports its own fraction of the total:

        AtomicProgress first_pass{p, 0.5f};  // the first half
        AtomicProgress second_pass{p, 0.5f}; // the second half
*/
class AtomicProgress
{
public:
    /// An instance without state, whose operations do nothing and whose canceled() is false.
    /**
        This constructor is separate and not explicit, so that a `= {}` default argument compiles with Clang.
    */
    AtomicProgress() { set_num_steps(1); }

    /// An instance that owns the state its shares report into, if \p create_state.
    explicit AtomicProgress(bool create_state, float share_of_total = 1.f) :
        m_share(share_of_total), m_state(create_state ? std::make_shared<State>() : nullptr)
    {
        set_num_steps(1);
    }

    /// A share of \p parent's own share, reporting into the same total.
    AtomicProgress(const AtomicProgress &parent, float share_of_parent) :
        m_share(parent.m_share * share_of_parent), m_state(parent.m_state)
    {
        set_num_steps(1);
    }

    /// A copy, written out because std::atomic, the type of m_taken, has no copy constructor.
    AtomicProgress(const AtomicProgress &o) :
        m_share(o.m_share), m_step_ticks(o.m_step_ticks), m_taken(o.m_taken.load(std::memory_order_relaxed)),
        m_state(o.m_state)
    {
    }
    AtomicProgress &operator=(const AtomicProgress &o)
    {
        m_share      = o.m_share;
        m_step_ticks = o.m_step_ticks;
        m_taken.store(o.m_taken.load(std::memory_order_relaxed), std::memory_order_relaxed);
        m_state = o.m_state;
        return *this;
    }

    /// The fraction of the job done, in [0, 1], or 0 without state.
    float progress() const
    {
        return m_state ? float(double(m_state->ticks.load(std::memory_order_relaxed)) / double(k_ticks)) : 0.f;
    }

    bool canceled() const { return m_state && m_state->canceled.load(std::memory_order_relaxed); }
    void cancel()
    {
        if (m_state)
            m_state->canceled.store(true, std::memory_order_relaxed);
    }

    /// Mark the whole job as finished; only the instance that owns the state may call this.
    void set_done()
    {
        if (m_state)
            m_state->ticks.store(k_ticks, std::memory_order_relaxed);
    }

    /// Report the rest of this instance's share as done.
    /**
        A loop that stops early calls this, so that the total still reaches 1.
    */
    void finish_share()
    {
        if (!m_state)
            return;

        const int64_t total = std::llround(double(m_share) * double(k_ticks));
        const int64_t taken = m_taken.exchange(total, std::memory_order_relaxed);
        if (taken < total)
            m_state->ticks.fetch_add(total - taken, std::memory_order_relaxed);
    }

    /// Set the number of increments in this instance's share, before the loop that reports them.
    void set_num_steps(int num_steps)
    {
        m_step_ticks = num_steps > 0 ? std::llround(double(m_share) * double(k_ticks) / double(num_steps)) : 0;
    }

    AtomicProgress &operator+=(int steps)
    {
        if (m_state && m_step_ticks)
        {
            const int64_t ticks = int64_t(steps) * m_step_ticks;
            m_state->ticks.fetch_add(ticks, std::memory_order_relaxed);
            m_taken.fetch_add(ticks, std::memory_order_relaxed);
        }
        return *this;
    }
    AtomicProgress &operator++() { return *this += 1; }

private:
    /// The fixed-point scale of the progress, since C++17's std::atomic<float> has no fetch_add.
    /**
        At this resolution, the rounding in set_num_steps() is negligible.
    */
    static constexpr int64_t k_ticks = int64_t(1) << 24;

    struct State
    {
        std::atomic<int64_t> ticks{0};        ///< The progress, in units of 1 / k_ticks
        std::atomic<bool>    canceled{false}; ///< Whether the caller has canceled the job
    };

    float   m_share      = 1.f;
    int64_t m_step_ticks = 0;
    /// The ticks this instance has reported, from which finish_share() computes the rest.
    /**
        It is atomic because the threads of a parallel loop share one instance.
    */
    std::atomic<int64_t>   m_taken{0};
    std::shared_ptr<State> m_state;
};
