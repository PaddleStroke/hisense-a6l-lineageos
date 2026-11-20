// SPDX-License-Identifier: Apache-2.0
// A6L GNSS, review 20 Nov 2026:
//  F8   XTRA download back-off after a failed injection (10 min doubling to 24 h, reset on success)
//  F12b a STOP is still sent after a START that got no answer, and after a (possibly stale) FINISHED indication
// Real GnssEngine over the in-process fake modem, no Android dependencies.
// Build: g++ -std=c++17 -O1 -g -pthread -fsanitize=address,undefined -I../lib review20261120_test.cpp ../lib/*.cpp \
//        -o r20261120 && ./r20261120
#include <cstdio>
#include <memory>
#include <thread>

#include "fake_modem.h"
#include "loc_client.h"
#include "loc_v02.h"
#include "qmi.h"

using namespace a6l;

static int gFail = 0, gPass = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (c) {                                                         \
            gPass++;                                                     \
        } else {                                                         \
            gFail++;                                                     \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
        }                                                                \
    } while (0)

static void testXtraBackoff() {
    const int64_t m = 60 * 1000, h = 60 * m;
    XtraBackoff b;
    CHECK(b.allow(0));
    const int64_t t0 = 5 * h;
    b.onResult(false, t0);   // first failure: 10 min
    CHECK(!b.allow(t0) && !b.allow(t0 + 10 * m - 1) && b.allow(t0 + 10 * m));
    b.onResult(false, t0 + 10 * m);   // second: 20 min
    CHECK(!b.allow(t0 + 29 * m) && b.allow(t0 + 30 * m));
    b.onResult(false, t0 + 30 * m);   // third: 40 min
    CHECK(b.nextMs() == t0 + 70 * m && b.failures() == 3);
    for (int i = 0; i < 20; i++) b.onResult(false, t0);   // capped at 24 h
    CHECK(b.nextMs() == t0 + 24 * h && !b.allow(t0 + 24 * h - 1) && b.allow(t0 + 24 * h));
    b.onResult(true, t0 + 1);   // success resets
    CHECK(b.failures() == 0 && b.allow(t0 + 1));
    b.onResult(false, t0 + 2);
    CHECK(b.nextMs() == t0 + 2 + 10 * m);
}

static std::unique_ptr<GnssEngine> mk(std::shared_ptr<FakeModem> fake, EngineListener* l) {
    EngineConfig cfg;
    cfg.retryMinMs = 20000;   // no automatic restart during the test
    cfg.retryMaxMs = 40000;
    return std::make_unique<GnssEngine>([fake] { return std::unique_ptr<Transport>(new FakeModemTransport(fake)); }, l,
                                        cfg, nullptr);
}

static qmi::Message finishedInd() {
    qmi::Message m;
    m.type = qmi::kIndication;
    m.msgId = loc::kIndFixSessionState;
    m.add(0x01, qmi::Writer().u32(loc::kSessionFinished));
    return m;
}

static void testStopOwed() {
    EngineListener l;
    {   // stale FINISHED (the modem still runs the session): the stop must still reach the modem
        auto fake = std::make_shared<FakeModem>();
        auto eng = mk(fake, &l);
        eng->begin();
        eng->setActive(true);
        CHECK(fake->waitFor([&] { return eng->sessionRunning() && fake->count(loc::kStart) == 1; }, 3000));
        fake->inject(finishedInd());
        CHECK(fake->waitFor([&] { return !eng->sessionRunning(); }, 2000));
        eng->setActive(false);
        CHECK(fake->waitFor([&] { return fake->count(loc::kStop) == 1; }, 2000));   // was: no STOP at all
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        CHECK(fake->count(loc::kStop) == 1 && fake->count(loc::kStart) == 1);
        eng->end();
    }
    {   // START without an answer: it may have been applied, the stop is sent
        auto fake = std::make_shared<FakeModem>();
        auto eng = mk(fake, &l);
        eng->begin();
        CHECK(fake->waitFor([&] { return eng->serviceUp() && fake->count(loc::kRegEvents) >= 1; }, 3000));
        {
            std::lock_guard<std::mutex> g(fake->mu);
            fake->silent[loc::kStart] = true;
        }
        eng->setActive(true);
        CHECK(fake->waitFor([&] { return fake->count(loc::kStart) == 1; }, 2000));
        eng->setActive(false);   // queued behind the START wait (5 s client timeout)
        {
            std::lock_guard<std::mutex> g(fake->mu);
            fake->silent.erase(loc::kStart);
        }
        CHECK(fake->waitFor([&] { return fake->count(loc::kStop) == 1; }, 9000));   // was: no STOP
        CHECK(!eng->sessionRunning());
        // an answered STOP settles it: no further STOP
        eng->setActive(false);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        CHECK(fake->count(loc::kStop) == 1);
        eng->end();
    }
    {   // unchanged: an accepted stop followed by FINISHED sends nothing more
        auto fake = std::make_shared<FakeModem>();
        auto eng = mk(fake, &l);
        eng->begin();
        eng->setActive(true);
        CHECK(fake->waitFor([&] { return eng->sessionRunning(); }, 3000));
        eng->setActive(false);
        CHECK(fake->waitFor([&] { return fake->count(loc::kStop) == 1 && !eng->sessionRunning(); }, 2000));
        fake->inject(finishedInd());
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        eng->setActive(false);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        CHECK(fake->count(loc::kStop) == 1);
        eng->end();
    }
}

int main() {
    testXtraBackoff();
    testStopOwed();
    printf("A6L_GNSS_REVIEW20261120 %s pass=%d fail=%d\n", gFail ? "FAIL" : "PASS", gPass, gFail);
    return gFail ? 1 : 0;
}
