// SPDX-License-Identifier: Apache-2.0
// Hisense A6L radio, review 20 Nov 2026 fixes, in the real hal/ModemCore.cpp over the fake modem (reuses the
// modemcore_tests.cc fake card/modem/listener; single slot) plus wire-format and HAL source contracts:
//  F1  radio power: DEVICE_NOT_READY on Set Operating Mode is retried; a request refused for good is committed when the
//      modem reaches that mode anyway (DMS operating-mode event -> radio state resynchronized, listeners told)
//  F2  WMS Set Broadcast Config: 16-bit element count
//  F3  MT call in SETUP: no voice path, hidden from getCurrentCalls (source contract); MO SETUP unchanged
//  F4  wake hold on call / SMS indications and on SMS delivery
//  F5  serving system indication merged into the cached view (PLMN, roaming, cell kept; nothing kept once unregistered)
//  F7  setDataAllowed acknowledged, setPreferredDataModem accepted before the modem is ready (source contracts)
//  F10 transfer-route MT SMS always SMSC-prefixed (message-waiting DCS that the form heuristic cannot classify)
//  F11a WMS Send Ack timeout
// Build/run: tests/run-host-tests.sh.
#define main modemcore_tests_main
#include "modemcore_tests.cc"
#undef main

#include <a6lqmi/sms.h>

#include <fstream>
#include <sstream>

using a6l::test::errResponse;
using a6l::test::okResponse;

static std::atomic<int> gNotReady{0};      // Set Operating Mode answers DEVICE_NOT_READY this many more times
static std::atomic<int> gSetModeReqs{0};
static std::atomic<bool> gFullServing{false};
static std::atomic<int> gWakeCalls{0}, gWakeMaxMs{0};

static std::string readSrc(const char* name) {
    std::ifstream f(std::string(A6L_HAL_DIR) + "/" + name);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}
static std::string bodyOf(const std::string& src, const std::string& sig) {
    auto at = src.find(sig);
    if (at == std::string::npos) return {};
    auto end = src.find("\n}\n", at);
    return src.substr(at, end == std::string::npos ? std::string::npos : end - at);
}

// PLMN 208/01 "Orange F", as the modem's full answer carries it
static Message& addPlmn(Message& m) {
    std::vector<uint8_t> v = {0xD0, 0x00, 0x01, 0x00, 8};
    for (char c : std::string("Orange F")) v.push_back(static_cast<uint8_t>(c));
    return m.raw(0x12, v);
}

static void wireAndContracts() {
    // ---- F2
    auto m = wms::buildSetBroadcastConfig({{4352, 4354, true}});
    auto* t = m.get(0x10);
    EXPECT(t && *t == (std::vector<uint8_t>{1, 0, 0x00, 0x11, 0x02, 0x11, 1}));
    std::vector<wms::BroadcastRange> many;
    for (int i = 0; i < 12; i++) many.push_back({static_cast<uint16_t>(100 + 3 * i), static_cast<uint16_t>(100 + 3 * i), true});
    auto m12 = wms::buildSetBroadcastConfig(many);
    EXPECT(m12.get(0x10) && m12.get(0x10)->size() == 2u + 5u * 12u);  // what the modem checks: 2 + 5 n
    EXPECT(m12.get(0x10) && (*m12.get(0x10))[0] == 12 && (*m12.get(0x10))[1] == 0);

    // ---- F1 wire format
    FakeModem fm;
    fm.setHandler([](uint32_t, const Message& req) -> std::optional<Message> { return okResponse(req.msgId); });
    fm.addService(kSvcDms);
    Client c(fm.transport(), "t");
    EXPECT(c.start({kSvcDms}));
    EXPECT(c.waitForServices({kSvcDms}, 2000).empty());
    EXPECT(dms::reportOperatingMode(c, true).ok());
    bool sent = false;
    for (auto& [s, msg] : fm.requests())
        if (s == kSvcDms && msg.msgId == dms::kSetEventReport && msg.get(0x14) && *msg.get(0x14) == std::vector<uint8_t>{1})
            sent = true;
    EXPECT(sent);
    c.stop();
    Message ev(MsgType::Indication, dms::kEventReportInd);
    EXPECT(!dms::parseOperatingModeEvent(ev));
    ev.u8(0x14, dms::kLowPower);
    EXPECT(dms::parseOperatingModeEvent(ev) && *dms::parseOperatingModeEvent(ev) == dms::kLowPower);

    // ---- F3 pure rule
    voice::CallInfo ci;
    ci.state = voice::kStateSetup;
    ci.direction = voice::kDirMt;
    EXPECT(voice::isMtSetup(ci));
    ci.direction = voice::kDirMo;
    EXPECT(!voice::isMtSetup(ci));  // MO behaviour unchanged
    ci.direction = voice::kDirMt;
    ci.state = voice::kStateIncoming;
    EXPECT(!voice::isMtSetup(ci));

    // ---- F5 pure merge
    nas::ServingSystem prev;
    prev.regState = nas::kRegistered;
    prev.radioIfs = {nas::kRifUmts};
    prev.hasPlmn = true;
    prev.mcc = 208;
    prev.mnc = 1;
    prev.description = "Orange F";
    prev.roaming = false;
    prev.lac = 792;
    prev.cid = 9143627;
    nas::ServingSystem ind;
    ind.regState = nas::kRegistered;
    ind.radioIfs = {nas::kRifUmts};
    EXPECT(nas::mergeServingIndication(prev, &ind));
    EXPECT(ind.hasPlmn && ind.mcc == 208 && ind.mnc == 1 && ind.description == "Orange F");
    EXPECT(ind.roaming && !*ind.roaming && ind.lac && *ind.lac == 792 && ind.cid && *ind.cid == 9143627u);
    nas::ServingSystem rat;  // RAT change: the PLMN stays, the old cell does not
    rat.regState = nas::kRegistered;
    rat.radioIfs = {nas::kRifLte};
    EXPECT(nas::mergeServingIndication(prev, &rat));
    EXPECT(rat.hasPlmn && rat.mcc == 208 && !rat.lac && !rat.cid);
    nas::ServingSystem other;  // the indication's own TLVs always win
    other.regState = nas::kRegistered;
    other.radioIfs = {nas::kRifUmts};
    other.hasPlmn = true;
    other.mcc = 228;
    other.mnc = 3;
    other.roaming = true;
    nas::mergeServingIndication(prev, &other);
    EXPECT(other.mcc == 228 && other.mnc == 3 && *other.roaming && !other.lac && !other.cid);
    nas::ServingSystem lost;  // not registered any more: nothing is carried
    lost.regState = nas::kSearching;
    EXPECT(!nas::mergeServingIndication(prev, &lost));
    EXPECT(!lost.hasPlmn && !lost.roaming);
    nas::ServingSystem fresh;  // previous view not registered: nothing to take
    fresh.regState = nas::kRegistered;
    EXPECT(!nas::mergeServingIndication(lost, &fresh));
    EXPECT(!fresh.hasPlmn);

    // ---- F11a
    EXPECT(wms::kSendAckTimeoutMs >= 35000 && wms::kSendAckTimeoutMs <= 60000);

    // ---- HAL source contracts (the AIDL files are not host-compiled)
    auto voiceSrc = readSrc("RadioMessagingVoice.cpp");
    auto gcc = bodyOf(voiceSrc, "A6lRadioVoice::getCurrentCalls(");
    EXPECT(!gcc.empty());
    auto skip = gcc.find("isMtSetup(c)) continue;"), map = gcc.find("callState(c.state)");
    EXPECT(skip != std::string::npos && map != std::string::npos && skip < map);  // F3: hidden before the state map
    auto dataSrc = readSrc("RadioNetworkData.cpp");
    auto sda = bodyOf(dataSrc, "A6lRadioData::setDataAllowed(");
    EXPECT(sda.find("setDataAllowedResponse(noError(serial))") != std::string::npos);  // F7
    EXPECT(readSrc("RadioImpl.h").find("setDataAllowed(int32_t serial, bool allow) override;") != std::string::npos);
    auto cfgSrc = readSrc("RadioSimModemConfig.cpp");
    auto spd = bodyOf(cfgSrc, "A6lRadioConfig::setPreferredDataModem(");
    EXPECT(!spd.empty() && spd.find("RadioError::RADIO_NOT_AVAILABLE") == std::string::npos);  // F7: never before the modem is up
    EXPECT(spd.find("mPendingDds = modemId;") != std::string::npos);
    auto omr = bodyOf(cfgSrc, "void A6lRadioConfig::onModemReady(");
    EXPECT(omr.find("mPendingDds.exchange(-1)") != std::string::npos && omr.find("setDefaultDataSub(") != std::string::npos);
    auto svc = readSrc("service.cpp");
    EXPECT(svc.find("ModemCore::get(1).addListener(cfg.get())") != std::string::npos);  // F7: onModemReady reaches it
    EXPECT(svc.find("ModemCore::setWakeHook(holdWakeLock)") != std::string::npos);      // F4
    EXPECT(svc.find("/sys/power/wake_lock") != std::string::npos);
}

int main(int argc, char** argv) {
    gLogLevel = 0;
    hoststub::logEcho() = argc > 1 && !strcmp(argv[1], "-v");
    wireAndContracts();

    android::base::SetProperty("ro.vendor.a6l.ril.slots", "1");
    gS.cardTlv = cardStatusTlv(0x0000, 0xFFFF, {{uim::kCardPresent, 0, uim::kAppStateReady}});
    auto* modem = new FakeModem();
    modem->setHandler([](uint32_t svc, const Message& req) -> std::optional<Message> {
        if (svc == kSvcDms && req.msgId == dms::kSetOperatingMode) {
            gSetModeReqs++;
            if (gNotReady > 0) {
                gNotReady--;
                return errResponse(req.msgId, kErrDeviceNotReady);
            }
        }
        if (svc == kSvcNas && req.msgId == nas::kGetServingSystem && gFullServing) {
            auto full = okResponse(req.msgId).raw(0x01, {1, 1, 1, 2, 1, nas::kRifUmts}).u8(0x10, 1);
            full.raw(0x1C, {0x18, 0x03}).raw(0x1D, {0x4B, 0x85, 0x8B, 0x00});  // LAC 792, cell 9143627
            return addPlmn(full);
        }
        return handler(svc, req);
    });
    ModemCore::setTransportFactory([modem] { return modem->transport(); });
    ModemCore::setWakeHook([](int ms) {
        gWakeCalls++;
        if (ms > gWakeMaxMs) gWakeMaxMs = ms;
    });
    for (auto s : kSvcs) modem->addService(s);
    auto& core = ModemCore::get(1);
    auto* l = new L();
    core.addListener(l);
    core.start();
    EXPECT(waitFor([&] { return core.ready() && l->ready >= 1; }));
    EXPECT_EQ(count(*modem, kSvcDms, dms::kSetEventReport), 1);  // F1: operating-mode reporting requested at init

    // ---- F1: the boot sequence (off, then on at once): ONLINE refused twice as "not ready", then accepted
    EXPECT(core.setRadioPower(false));
    gNotReady = 2;
    int before = gSetModeReqs;
    EXPECT(core.setRadioPower(true));  // was: MODEM_ERR to Android, radio reported OFF for good
    EXPECT_EQ(gSetModeReqs - before, 3);
    EXPECT(core.radioOn());
    {
        std::lock_guard<std::mutex> g(gS.lock);
        EXPECT_EQ(gS.opMode, dms::kOnline);
    }
    EXPECT(hoststub::logContains("after 2 retries, modem was not ready"));
    // bounded: a modem that stays "not ready" is given up after about 3 s (and the failure is reported)
    EXPECT(core.setRadioPower(false));
    gNotReady = 1000;
    before = gSetModeReqs;
    auto t0 = std::chrono::steady_clock::now();
    EXPECT(!core.setRadioPower(true));
    auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    EXPECT(took >= 2500 && took < 6000);
    EXPECT(gSetModeReqs - before >= 15 && gSetModeReqs - before <= 25);
    EXPECT(!core.radioOn());
    EXPECT(!ModemCore::powerVote().wants(0));
    // ... and the modem goes online by itself afterwards (13 Oct): the event resynchronizes the cached state and the
    // refused request is committed, so Android is told ON instead of staying at "radio off"
    int powerBefore = l->power;
    {
        std::lock_guard<std::mutex> g(gS.lock);
        gS.opMode = dms::kOnline;
    }
    Message modeEv(MsgType::Indication, dms::kEventReportInd);
    modeEv.u8(0x14, dms::kOnline);
    modem->indicate(kSvcDms, modeEv);
    EXPECT(waitFor([&] { return core.radioOn(); }));
    EXPECT(waitFor([&] { return l->power > powerBefore && l->lastPower; }));
    EXPECT(ModemCore::powerVote().wants(0));
    EXPECT(hoststub::logContains("was refused but the modem is in that mode now"));
    gNotReady = 0;
    // the modem drops to low power without a request: Android is told OFF
    powerBefore = l->power;
    {
        std::lock_guard<std::mutex> g(gS.lock);
        gS.opMode = dms::kLowPower;
    }
    Message lowEv(MsgType::Indication, dms::kEventReportInd);
    lowEv.u8(0x14, dms::kLowPower);
    modem->indicate(kSvcDms, lowEv);
    EXPECT(waitFor([&] { return !core.radioOn() && l->power > powerBefore && !l->lastPower; }));
    // an event that changes nothing tells nobody
    EXPECT(core.setRadioPower(true));
    EXPECT(waitFor([&] { return l->lastPower.load(); }));
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    powerBefore = l->power;
    modem->indicate(kSvcDms, modeEv);
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    EXPECT_EQ(l->power.load(), powerBefore);
    EXPECT(core.radioOn());

    // ---- F3: MT call in SETUP -> no voice path; INCOMING -> still none; answered -> voice path
    int wakeBefore = gWakeCalls;
    Message setup(MsgType::Indication, voice::kAllCallStatusInd);
    setup.raw(0x01, {1, 1, voice::kStateSetup, 0, voice::kDirMt, 3, 0, 0});
    modem->indicate(kSvcVoice, setup);
    EXPECT(waitFor([&] { return core.calls().size() == 1; }));
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    EXPECT(android::base::GetProperty("vendor.a6l.voice.active", "0") != "1");  // was: voice path ON for ~1 s
    EXPECT(voice::isMtSetup(core.calls()[0]));
    EXPECT(gWakeCalls > wakeBefore);  // F4: the indication holds the phone awake
    Message incoming(MsgType::Indication, voice::kAllCallStatusInd);
    incoming.raw(0x01, {1, 1, voice::kStateIncoming, 0, voice::kDirMt, 3, 0, 0});
    modem->indicate(kSvcVoice, incoming);
    EXPECT(waitFor([&] { return !core.calls().empty() && core.calls()[0].state == voice::kStateIncoming; }));
    EXPECT(android::base::GetProperty("vendor.a6l.voice.active", "0") != "1");
    Message active(MsgType::Indication, voice::kAllCallStatusInd);
    active.raw(0x01, {1, 1, voice::kStateConversation, 0, voice::kDirMt, 3, 0, 0});
    modem->indicate(kSvcVoice, active);
    EXPECT(waitFor([] { return android::base::GetProperty("vendor.a6l.voice.active", "") == "1"; }));
    Message ended(MsgType::Indication, voice::kAllCallStatusInd);
    ended.raw(0x01, {1, 1, voice::kStateEnd, 0, voice::kDirMt, 3, 0, 0});
    modem->indicate(kSvcVoice, ended);
    EXPECT(waitFor([] { return android::base::GetProperty("vendor.a6l.voice.active", "") == "0"; }));
    // MO call in SETUP keeps the voice path, as before
    Message moSetup(MsgType::Indication, voice::kAllCallStatusInd);
    moSetup.raw(0x01, {1, 2, voice::kStateSetup, 0, voice::kDirMo, 3, 0, 0});
    modem->indicate(kSvcVoice, moSetup);
    EXPECT(waitFor([] { return android::base::GetProperty("vendor.a6l.voice.active", "") == "1"; }));
    Message moEnd(MsgType::Indication, voice::kAllCallStatusInd);
    moEnd.raw(0x01, {1, 2, voice::kStateEnd, 0, voice::kDirMo, 3, 0, 0});
    modem->indicate(kSvcVoice, moEnd);
    EXPECT(waitFor([] { return android::base::GetProperty("vendor.a6l.voice.active", "") == "0"; }));

    // ---- F5: full view (PLMN, home, cell), then an indication without the optional TLVs (11 Oct, during a call)
    gFullServing = true;
    auto full = core.serving(true);
    EXPECT(full && full->hasPlmn && full->mccStr() == "208" && full->mncStr() == "01" && full->lac && *full->lac == 792);
    Message bare(MsgType::Indication, nas::kGetServingSystem);
    bare.raw(0x01, {1, 1, 1, 2, 1, nas::kRifUmts});
    int servingReqs = count(*modem, kSvcNas, nas::kGetServingSystem);
    modem->indicate(kSvcNas, bare);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    {
        auto s = core.serving();
        EXPECT(s && s->hasPlmn && s->mccStr() == "208" && s->description == "Orange F");  // was: no PLMN, "{, , }"
        EXPECT(s && s->roaming && !*s->roaming && s->lac && *s->lac == 792 && s->cid && *s->cid == 9143627u);
    }
    EXPECT_EQ(count(*modem, kSvcNas, nas::kGetServingSystem), servingReqs);  // merged: no extra query needed
    // registration lost: nothing stale is kept
    Message gone(MsgType::Indication, nas::kGetServingSystem);
    gone.raw(0x01, {2, 2, 2, 2, 0});
    modem->indicate(kSvcNas, gone);
    EXPECT(waitFor([&] {
        auto s = core.serving();
        return s && s->regState == nas::kSearching && !s->hasPlmn && !s->lac;
    }));
    // registered again, the indication has no PLMN and there is nothing to take it from: completed by a full query
    servingReqs = count(*modem, kSvcNas, nas::kGetServingSystem);
    modem->indicate(kSvcNas, bare);
    EXPECT(waitFor([&] {
        auto s = core.serving();
        return s && s->regState == nas::kRegistered && s->hasPlmn && s->mccStr() == "208";
    }));
    EXPECT_EQ(count(*modem, kSvcNas, nas::kGetServingSystem), servingReqs + 1);
    gFullServing = false;

    // ---- F10 + F4: transfer-route MT SMS, message-waiting DCS 0xD8 with 24 septets: the form heuristic cannot
    // classify it (it left it unprefixed); the transfer route is always a bare TPDU -> always SMSC(00) + TPDU
    std::vector<uint8_t> tpdu = *unhex("040B913366336322F800D862809281140480" "18");
    for (int i = 0; i < 21; i++) tpdu.push_back(0x41);
    EXPECT(a6l::sms::detectForm(tpdu) == a6l::sms::SmscForm::Auto);  // the case the heuristic gets wrong
    Message sms(MsgType::Indication, wms::kSetEventReport);
    std::vector<uint8_t> t11 = {0 /*send ack*/, 0x01, 0, 0, 0, wms::kFormatGwPp, static_cast<uint8_t>(tpdu.size()), 0};
    t11.insert(t11.end(), tpdu.begin(), tpdu.end());
    sms.raw(0x11, t11);
    int smsBefore = l->sms;
    gWakeMaxMs = 0;
    wakeBefore = gWakeCalls;
    modem->indicate(kSvcWms, sms);
    EXPECT(waitFor([&] { return l->sms > smsBefore; }));
    {
        std::lock_guard<std::mutex> g(l->m);
        EXPECT_EQ(l->lastPdu.size(), tpdu.size() + 1);
        EXPECT(!l->lastPdu.empty() && l->lastPdu[0] == 0x00 && l->lastPdu[1] == 0x04);
    }
    EXPECT(gWakeCalls >= wakeBefore + 2);                    // F4: at receipt and at delivery (ACK expected)
    EXPECT_EQ(gWakeMaxMs.load(), ModemCore::kWakeSmsMs);
    EXPECT(core.ackLastSms(true, 0, 0));
    // an ordinary DELIVER is still delivered with exactly one prefix
    std::vector<uint8_t> plain = *unhex("040B913366336322F80000628092811404800AC1B0B83C7EBBCB2E17");
    Message sms2(MsgType::Indication, wms::kSetEventReport);
    std::vector<uint8_t> t11b = {0, 0x02, 0, 0, 0, wms::kFormatGwPp, static_cast<uint8_t>(plain.size()), 0};
    t11b.insert(t11b.end(), plain.begin(), plain.end());
    sms2.raw(0x11, t11b);
    smsBefore = l->sms;
    modem->indicate(kSvcWms, sms2);
    EXPECT(waitFor([&] { return l->sms > smsBefore; }));
    {
        std::lock_guard<std::mutex> g(l->m);
        EXPECT_EQ(l->lastPdu.size(), plain.size() + 1);
        EXPECT(!l->lastPdu.empty() && l->lastPdu[0] == 0x00);
    }
    EXPECT(core.ackLastSms(true, 0, 0));

    printf("a6l-review20261120 tests: %d passed, %d failed\n", gPass, gFail);
    fflush(stdout);
    std::_Exit(gFail ? 1 : 0);
}
