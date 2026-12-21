#include "co/unitest.h"
#include "co/co.h"
#include "co/thread.h"

#include "../src/co/buffer.h"
#include "../src/co/idgen.h"
#include "../src/co/sched.h"

namespace test {

int g_x, g_y;

#if defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__))
static tb_context_from_t* g_shadow_from = nullptr;
static uint64_t* g_shadow_slots = nullptr;
static void* g_shadow_ctx_before = nullptr;
static const void* g_shadow_priv_before = nullptr;
static void* g_shadow_ctx_after = nullptr;
static const void* g_shadow_priv_after = nullptr;
static bool g_shadow_called = false;

static void shadow_store_entry(tb_context_from_t from) {
    (void)from;
    g_shadow_called = true;

    volatile tb_context_from_t* const vf = g_shadow_from;
    g_shadow_ctx_before = vf->ctx;
    g_shadow_priv_before = vf->priv;

    // Write to all 32 bytes of the callee shadow store. This is a legal
    // ABI operation and must not overwrite the from argument.
    volatile uint64_t* const p = g_shadow_slots;
    for (int i = 0; i < 4; ++i) {
        p[i] = 0xA5A5A5A5DEADBEEFull ^ (uint64_t)i;
    }

    g_shadow_ctx_after = vf->ctx;
    g_shadow_priv_after = vf->priv;

    // Return to the context that jumped into the entry function.
    tb_context_jump(g_shadow_ctx_before, nullptr);
}
#endif

DEF_test(co) {
    DEF_case(Buffer) {
        void* pbuf = 0;
        co::Buffer& buf = *(co::Buffer*)&pbuf;

        EXPECT_EQ(buf.size(), 0);
        EXPECT_EQ(buf.capacity(), 0);

        buf.append("hello world", 11);
        EXPECT_EQ(buf.size(), 11);
        EXPECT_EQ(buf.capacity(), 11);

        buf.append("1234567890", 10);
        EXPECT_EQ(buf.size(), 21);
        EXPECT_GE(buf.capacity(), 21u);

        buf.clear();
        EXPECT_EQ(buf.size(), 0);
        EXPECT_GE(buf.capacity(), 21u);

        buf.reset();
        EXPECT_EQ(buf.size(), 0);
        EXPECT_EQ(buf.capacity(), 0);
    }

    DEF_case(IdGen) {
        co::IdGen g;
        int x = g.pop();
        EXPECT_EQ(x, 0);

        for (int i = 1; i <= 4095; ++i) {
            x = g.pop();
        }
        EXPECT_EQ(x, 4095);

        x = g.pop();
        EXPECT_EQ(x, 4096);

        g.push(x);
        g.push(x - 1);

        x = g.pop();
        EXPECT_EQ(x, 4095);
        x = g.pop();
        EXPECT_EQ(x, 4096);

        g.push(7);
        x = g.pop();
        EXPECT_EQ(x, 7);

        for (int i = 0; i <= 4096; i++) {
            g.push(i);
        }

        for (int i = 0; i <= (1 << 18); ++i) {
            x = g.pop();
        }

        EXPECT_EQ(x, 1 << 18);
        g.push(x);

        x = g.pop();
        EXPECT_EQ(x, 1 << 18);

        for (int i = 0; i <= (1 << 18); ++i) {
            g.push(i);
        }

        x = g.pop();
        EXPECT_EQ(x, 0);
    }

    int v = 0;

    DEF_case(go_transfer) {
        co::wait_group wg(1);
        int calls = 0;
        {
            co::once_closure task([wg, &calls] {
                ++calls;
                wg.done();
            });
            co::go(std::move(task));
            EXPECT(!task);
        }
        wg.wait();
        EXPECT_EQ(calls, 1);
    }

    DEF_case(wait_group) {
        co::atomic_store(&v, 0);
        co::wait_group wg;
        wg.add(8);
        for (int i = 0; i < 7; ++i) {
            go([wg, &v]() {
                co::atomic_inc(&v);
                wg.done();
            });
        }

        std::thread([wg, &v]() {
            co::atomic_inc(&v);
            wg.done();
        }).detach();

        // single waiter
        wg.wait();
        EXPECT_EQ(v, 8);
        v = 0;

        // multiple waiters
        co::wait_group wg2(2);
        wg.add(2);
        go([wg, wg2, &v]{
            wg.wait();
            co::atomic_inc(&v);
            wg2.done();
        });
        std::thread([wg, wg2, &v]{
            wg.wait();
            co::atomic_inc(&v);
            wg2.done();
        }).detach();

        go([wg]{
            wg.done();
        });
        std::thread([wg]{
            wg.done();
        }).detach();

        wg2.wait();
        EXPECT_EQ(v, 2);

        // all done() called before wait 
        wg.add(1);
        wg2.add(1);
        go([wg, wg2, &v]{
            co::atomic_inc(&v, co::mo_relaxed);
            wg.done();
            wg2.done();
        });

        wg2.wait();
        wg.wait();
        EXPECT_EQ(v, 3);
    }

    DEF_case(mutex) {
        co::atomic_store(&v, 0);

        co::mutex m;
        co::wait_group wg;

        m.lock();
        EXPECT_EQ(m.try_lock(), false);
        m.unlock();
        EXPECT_EQ(m.try_lock(), true);
        m.unlock();

        wg.add(16);
        for (int i = 0; i < 12; ++i) {
            go([wg, m, &v]() {
                co::mutex_guard g(m);
                ++v;
                wg.done();
            });
        }

        for (int i = 0; i < 4; ++i) {
            std::thread([wg, m, &v]() {
                co::mutex_guard g(m);
                ++v;
                wg.done();
            }).detach();
        }

        wg.wait();
        EXPECT_EQ(v, 16);
        v = 0;

        wg.add(16);
        for (int i = 0; i < 16; ++i) {
            go([wg, m, &v] {
                co::mutex_guard g(m);
                ++v;
                wg.done();
            });
        }
        wg.wait();
        EXPECT_EQ(v, 16);
        v = 0;
    }

    DEF_case(event) {
        {
            co::event ev;
            co::wait_group wg(2);
            v = 777;

            go([wg, ev, &v]() {
                co::atomic_store(&v, 0);
                ev.wait();
                if (v == 1) v = 2;
                wg.done();
            });

            go([wg, ev, &v]() {
                while (v != 0) co::sleep(1);
                v = 1;
                ev.notify_one();
                wg.done();
            });

            wg.wait();
            EXPECT_EQ(v, 2);

            EXPECT_EQ(ev.wait(0), false);
            EXPECT_EQ(ev.wait(0), false);
            ev.notify_one();
            EXPECT_EQ(ev.wait(0), true);
            EXPECT_EQ(ev.wait(0), false);
            EXPECT_EQ(ev.wait(0), false);

            v = 0;
            wg.add(8);
            for (int i = 0; i < 7; ++i) {
                go([wg, ev, &v]() {
                    co::atomic_inc(&v);
                    ev.wait();
                    co::atomic_dec(&v);
                    wg.done();
                });
            }
            std::thread([wg, ev, &v]() {
                co::atomic_inc(&v);
                ev.wait();
                co::atomic_dec(&v);
                wg.done();
            }).detach();

            while (v != 8) co::sleep(1);
            co::sleep(1);
            ev.notify_all();
            wg.wait();
            EXPECT_EQ(v, 0);
            EXPECT_EQ(ev.wait(0), false);

            wg.add(2);
            go([wg, ev, &v]() {
                co::atomic_inc(&v);
                while (v < 2) co::sleep(1);
                ev.wait(1);
                co::atomic_inc(&v);
                wg.done();
            });
            std::thread([wg, ev, &v]() {
                co::atomic_inc(&v);
                while (v < 2) co::sleep(1);
                ev.wait(1);
                co::atomic_inc(&v);
                wg.done();
            }).detach();

            while (v < 4) co::sleep(1);
            ev.notify_all();
            wg.wait();
            EXPECT_EQ(v, 4);
            EXPECT_EQ(ev.wait(0), true);
            EXPECT_EQ(ev.wait(0), false);
        }
        {
            co::event ev(true, true); // manual reset
            co::wait_group wg(1);

            go([wg, ev, &v]() {
                if (ev.wait(32)) {
                    ev.reset();
                    v = 1;
                }
                wg.done();
            });

            wg.wait();
            EXPECT_EQ(v, 1);
            v = 0;

            EXPECT_EQ(ev.wait(0), false);
            EXPECT_EQ(ev.wait(0), false);
            ev.notify_one();
            EXPECT_EQ(ev.wait(0), true);
            EXPECT_EQ(ev.wait(0), true);

            ev.reset();
            EXPECT_EQ(ev.wait(0), false);
            EXPECT_EQ(ev.wait(0), false);
        }
    }

    DEF_case(shadow_store) {
#if defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__))
        const size_t stack_size = 256 * 1024;
        char* const stack = (char*) co::valloc(stack_size);
        runtime_assert(stack);
        const tb_context_t ctx = tb_context_make(stack, stack_size, shadow_store_entry);
        const auto base = (const char*) ctx;

        // The context-function entry rsp is context + 104, so the 32-byte
        // shadow store occupies [context + 112, context + 144).
        const auto from = *(const char* const*) (base + 96);
        const size_t from_offset = (size_t) (from - base);
        EXPECT_GE(from_offset, (size_t) 144);

        if (from_offset >= 144) {
            g_shadow_from = (tb_context_from_t*) from;
            g_shadow_slots = (uint64_t*) (base + 112);
            g_shadow_ctx_before = nullptr;
            g_shadow_ctx_after = nullptr;
            g_shadow_priv_before = nullptr;
            g_shadow_priv_after = nullptr;
            g_shadow_called = false;

            int sentinel = 0;
            tb_context_jump(ctx, &sentinel);

            EXPECT(g_shadow_called);
            EXPECT(g_shadow_ctx_before != nullptr);
            EXPECT(g_shadow_ctx_after == g_shadow_ctx_before);
            EXPECT(g_shadow_priv_before == (const void*) &sentinel);
            EXPECT(g_shadow_priv_after == (const void*) &sentinel);
        }

        co::vfree(stack, stack_size);
#endif
    }

    DEF_case(pool) {
        co::pool pool(
            []() { return (void*) co::_new<int>(0); },
            [](void* p) { co::_delete((int*)p); },
            8192
        );

        co::wait_group wg;
        wg.add(1);
        go([pool, wg]() {
            {
                co::pool_guard<int> p(pool);
                g_x = *p; // 0
                ++*p;     // -> 1
            }
            {
                co::pool_guard<int> p(pool);
                g_y = *p; // 1
            }
            wg.done();
        });

        wg.wait();
        EXPECT_EQ(g_x, 0);
        EXPECT_EQ(g_y, 1);
    }
}

} // test
