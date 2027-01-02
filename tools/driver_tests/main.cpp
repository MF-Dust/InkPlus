#include <cassert>
#include <cstdio>
#include <cstring>
#include "ESP8266WiFi.h"
#include "net/wifi_manager.h"
#include "SPI.h"
#include "Wire.h"
#include "SDFS.h"
#include "SdFat.h"
#include "canvas.h"
#include "drivers/input_driver.h"
#include "drivers/sensor_driver.h"
#include "drivers/vfs_sd.h"
#include "mount_table.h"
#include "panels/panel_il3820.h"
#include "platform/platform_hal.h"

namespace platform {
void stopNetwork() { WiFi.disconnect(false); }
uint32_t randomU32() { return 42; }
uint32_t millisNow() { return now; }
void delayMs(uint32_t ms) { delay(ms); }
void yieldCpu() {}
void spiBegin(int8_t, int8_t, int8_t, int8_t) {}
void spiEnd() {}
void i2cBegin(int8_t, int8_t, uint32_t) {}
void i2cSetClock(uint32_t) {}
void i2cEnd() {}
bool i2cBusReady() { return true; }
float readBatteryVolts() { return 4; }
uint32_t freeHeapBytes() { return 0; }
}  // namespace platform

void testKeys() {
    for (int pin : {3, 5}) {
        drivers::BusManager bus;
        bus.init();
        drivers::InputDriver keys(bus);
        keys.setRightKeyMode(0);
        bool down;
        for (unsigned i = 0; i < 10; ++i) {
            held[3] = i % 2;
            held[5] = !held[3];
            assert(keys.poll(i * 10, down) == core::Action::kNone);
            assert(!keys.lockedRightPin() && modes[5] == INPUT_PULLUP);
        }
        held[3] = held[5] = true;
        keys.poll(100, down);
        keys.poll(130, down);
        assert(!keys.lockedRightPin());
        held[3] = held[5] = false;
        held[pin] = true;
        keys.poll(140, down);
        keys.poll(164, down);
        assert(!keys.lockedRightPin());
        keys.poll(165, down);
        assert(keys.lockedRightPin() == pin);
        assert(modes[5] == (pin == 5 ? INPUT_PULLUP : OUTPUT));
        // Re-applying Auto mode (e.g. saving an unrelated setting) must preserve the auto-locked pin
        // and active debounce state.
        keys.setRightKeyMode(0);
        assert(keys.lockedRightPin() == pin && bus.rightKeyPin() == pin);
        assert(modes[5] == (pin == 5 ? INPUT_PULLUP : OUTPUT));
        held[pin] = false;
        keys.poll(220, down);
        assert(keys.poll(245, down) == core::Action::kNext);
        const uint8_t otherMode = (pin == 3) ? 2u : 1u;
        const uint8_t otherPin = (pin == 3) ? 5u : 3u;
        keys.setRightKeyMode(otherMode);
        assert(keys.lockedRightPin() == otherPin && bus.rightKeyPin() == otherPin);
        keys.setRightKeyMode(0);
        assert(!keys.lockedRightPin() && !bus.rightKeyPin());
    }
}

void testRtc() {
    drivers::BusManager bus;
    bus.init();
    drivers::SensorDriver sensor(bus);
    telemetry::DateTime utc{2026, 12, 20, 10, 25, 12}, result{};
    Wire.regs[14] = 2;
    Wire.regs[15] = 1;
    Wire.regs[13] = 0xff;
    for (int i = 0; i < 7; ++i) {
        utc.day = 20 + i;
        assert(sensor.writeRtcUtc(utc));
        assert(Wire.regs[3] == (1 << i) && Wire.regs[13] == 0 && Wire.regs[15] == 0x40);
        assert(sensor.readRtcUtc(result) && result.seconds() == utc.seconds());
    }
    Wire.regs[15] |= 1;
    assert(!sensor.readRtcUtc(result));
    assert(sensor.readRtcDiag(result).status == telemetry::RtcStatus::Stopped);
    Wire.regs[15] = 0x40;
    Wire.regs[1] = 0x1a;
    assert(!sensor.readRtcUtc(result));
    assert(sensor.readRtcDiag(result).status == telemetry::RtcStatus::Invalid);
    uint8_t failStep = 0;
    Wire.corruptWrite = true;
    assert(!sensor.writeRtcUtc(utc, &failStep) && failStep == 9u);
    Wire.corruptWrite = false;
    assert(sensor.writeRtcUtc(utc, &failStep) && failStep == 0u);
    Wire.regs[7] = 0;
    assert(!sensor.readRtcUtc(result));
    assert(sensor.readRtcDiag(result).status == telemetry::RtcStatus::NoMarker);
    // VLF must take precedence even when backup loss also cleared the 0xD7 marker.
    Wire.regs[14] = 2;
    {
        const auto diag = sensor.readRtcDiag(result);
        assert(diag.status == telemetry::RtcStatus::LostPower && diag.marker == 0 && diag.flags == 2);
    }
    Wire.regs[7] = 0xd7;
    assert(!sensor.readRtcUtc(result));
    assert(sensor.readRtcDiag(result).status == telemetry::RtcStatus::LostPower);
    Wire.regs[14] = 0;
    Wire.txError = 2;
    {
        const auto diag = sensor.readRtcDiag(result);
        assert(diag.status == telemetry::RtcStatus::Io && diag.i2cError == 2);
    }
    Wire.txError = 0;
    Wire.shortReadCount = 4;
    {
        const auto diag = sensor.readRtcDiag(result);
        assert(diag.status == telemetry::RtcStatus::Io && diag.i2cError == 0x84u);
    }
    Wire.shortReadCount = -1;
    // Transient repeated-start NACK must recover via STOP+START fallback / retry.
    Wire.txErrorOnce = 1;
    assert(sensor.readRtcDiag(result).status == telemetry::RtcStatus::Ok);
    Wire.txErrorOnce = 2;
    assert(sensor.readRtcDiag(result).status == telemetry::RtcStatus::Ok);
    assert(sensor.readRtcDiag(result).status == telemetry::RtcStatus::Ok);
    assert(telemetry::shtCrc(0xbe, 0xef) == 0x92);
    assert(bus.mode() == drivers::BusMode::kIdle);
}

void testPanel() {
    drivers::BusManager bus;
    bus.init();
    panels::PanelIl3820 panel(bus);
    uint8_t fb[4736];
    gfx::Canvas canvas(fb, 296, 128);
    for (bool flipped : {false, true}) {
        panel.setFlipped(flipped);
        for (bool portrait : {false, true}) {
            canvas.setPortrait(portrait);
            for (int x : {0, 9, canvas.width() - 1}) {
                for (int y : {0, 18, canvas.height() - 1}) {
                    canvas.clear(true);
                    canvas.setPixel(x, y);
                    assert(panel.flush(fb, 296, 128, portrait, core::RefreshMode::kFullClean, canvas.bounds()));
                    int px = portrait ? 127 - x : y;
                    int py = portrait ? 295 - y : 295 - x;
                    if (flipped) {
                        px = 127 - px;
                        py = 295 - py;
                    }
                    std::vector<uint8_t> expected(4736, 0xff);
                    expected[py * 16 + px / 8] ^= 0x80 >> (px % 8);
                    assert(SPI.ram == expected);
                    assert(SPI.bursts == 74);
                    SPI.ram.clear();
                    assert(panel.pollComplete() && SPI.ram == expected);
                    assert(SPI.bursts == 74);
                    assert(panel.flush(fb, 296, 128, portrait, core::RefreshMode::kPartialRect,
                                       {int16_t(x), int16_t(y), 1, 1}));
                    expected = {expected[py * 16 + px / 8]};
                    assert(SPI.ram == expected);
                    assert(panel.pollComplete() && SPI.ram == expected);
                }
            }
        }
    }
    panel.setFlipped(false);
    assert(panel.flush(fb, 296, 128, false, core::RefreshMode::kFullClean, canvas.bounds()));
    assert(panel.pollComplete());
    assert(panel.flush(fb, 296, 128, false, core::RefreshMode::kPartialRect, {0, 0, 8, 8}));
    assert(panel.pollComplete());
    // Verify idle charge-pump power-off after 2500 ms (Option A), safely deferred while key held.
    assert(panel.boosterActive());
    SPI.updateCtrl = 0;
    panel.tickIdle(now - 5u);  // loop() timestamp precedes the end of the RAM mirror.
    assert(panel.boosterActive() && SPI.updateCtrl == 0);
    panel.tickIdle(now + 2499u);
    assert(panel.boosterActive() && SPI.updateCtrl == 0);
    held[0] = true;
    panel.tickIdle(now + 2600u);
    assert(panel.boosterActive() && SPI.updateCtrl == 0);
    held[0] = false;
    now += 2600u;
    busy = true;
    const auto started = now;
    panel.tickIdle(now);
    assert(now == started && panel.isBusy() && SPI.updateCtrl == 0x83);
    assert(bus.mode() == drivers::BusMode::kIdle && modes[0] == INPUT_PULLUP);
    assert(!panel.pollComplete());
    busy = false;
    assert(panel.pollComplete() && !panel.isBusy() && !panel.boosterActive());
    assert(!panel.consumeCompleteError());

    // A clock update during low-power idle can release the booster immediately
    // after its second RAM write. Never power down in the middle of a refresh.
    assert(panel.flush(fb, 296, 128, false, core::RefreshMode::kPartialRect, {0, 0, 8, 8}));
    panel.tickIdle(now, true);
    assert(SPI.updateCtrl == 0xC4 && panel.pollComplete());
    held[5] = true;
    panel.tickIdle(now, true);
    assert(!panel.isBusy() && panel.boosterActive());
    held[5] = false;
    panel.tickIdle(now, true);
    assert(panel.isBusy() && SPI.updateCtrl == 0x83);
    assert(panel.waitIdle() && !panel.boosterActive());

    assert(SPI.border == 0x33);
    canvas.clear(true);
    panel.setInverted(true);
    assert(panel.flush(fb, 296, 128, false, core::RefreshMode::kPartialRect, {0,0,8,8}));
    assert(SPI.border == 0x30 && SPI.ram == std::vector<uint8_t>(4736, 0));
    panel.setInverted(false);
    SPI.ram.clear();
    assert(panel.pollComplete() && SPI.ram == std::vector<uint8_t>(4736, 0));
    assert(panel.flush(fb, 296, 128, false, core::RefreshMode::kPartialRect, {0,0,8,8}));
    assert(SPI.border == 0x33 && SPI.ram == std::vector<uint8_t>(4736, 0xff));
    assert(panel.pollComplete());
    // Toggling flip forces a full clean and latches flipped_ across the second RAM mirror write.
    canvas.clear(true);
    canvas.setPixel(0, 0);
    panel.setFlipped(true);
    assert(panel.flush(fb, 296, 128, false, core::RefreshMode::kPartialRect, {0, 0, 8, 8}));
    assert(SPI.ram.size() == 4736 && SPI.updateCtrl == 0xC7);
    {
        const auto firstRam = SPI.ram;
        panel.setFlipped(false);  // must NOT change the latched mirror write
        SPI.ram.clear();
        assert(panel.pollComplete() && SPI.ram == firstRam);
    }
    assert(panel.flush(fb, 296, 128, false, core::RefreshMode::kPartialRect, {0, 0, 8, 8}));
    assert(SPI.ram.size() == 4736 && SPI.updateCtrl == 0xC7 && panel.pollComplete());
    held[0] = true;
    assert(!bus.waitSharedKeysReleased(50));
    assert(panel.hibernate().code == core::ErrorCode::kBusy && SPI.command != 0x10);
    held[0] = false;
    busy = true;
    assert(panel.hibernate().code == core::ErrorCode::kTimeout && SPI.command != 0x10);
    busy = false;
    assert(panel.init());
    assert(panel.flush(fb, 296, 128, true, core::RefreshMode::kFullClean, canvas.bounds()));
    assert(panel.hibernate().ok() && SPI.command == 0x10);
    assert(SPI.data.size() == 1 && SPI.data.front() == 1);
    assert(bus.mode() == drivers::BusMode::kIdle);
}

void testPanelWindowsAndRecovery() {
    drivers::BusManager bus;
    bus.init();
    panels::PanelIl3820 panel(bus);
    uint8_t fb[4736];
    gfx::Canvas canvas(fb, 296, 128);
    assert(!panel.flush(nullptr, 296, 128, false, core::RefreshMode::kFullClean, canvas.bounds()));
    assert(!panel.flush(fb, 128, 296, true, core::RefreshMode::kFullClean, canvas.bounds()));
    assert(!panel.isBusy() && bus.mode() == drivers::BusMode::kIdle);
    for (unsigned i = 0; i < sizeof(fb); ++i) fb[i] = uint8_t(i * 137 + i / 17);
    for (bool inverted : {false, true}) {
        panel.setInverted(inverted);
        assert(panel.flush(fb, 296, 128, false, core::RefreshMode::kFullClean, canvas.bounds()));
        assert(panel.pollComplete());
        for (bool portrait : {false, true}) {
            canvas.setPortrait(portrait);
            // Deliberately non-aligned physical window, 5 bytes per row, 3 bursts plus tail.
            const core::Rect dirty = portrait ? core::Rect{82, 149, 35, 43} : core::Rect{149, 11, 43, 35};
            std::vector<uint8_t> expected;
            for (int y = 104; y < 147; ++y) {
                for (int x = 8; x < 48; x += 8) {
                    uint8_t b = 0;
                    for (int i = 0; i < 8; ++i) {
                        const bool black = portrait ? canvas.getPixel(127 - x - i, 295 - y)
                                                    : canvas.getPixel(295 - y, x + i);
                        if (black == inverted) b |= 0x80u >> i;
                    }
                    expected.push_back(b);
                }
            }
            assert(panel.flush(fb, 296, 128, portrait, core::RefreshMode::kPartialRect, dirty));
            assert(SPI.ram == expected && SPI.bursts == 4);
            SPI.ram.clear();
            assert(panel.pollComplete() && SPI.ram == expected && SPI.bursts == 4);
        }
    }

    // Rollover, stuck power-off, BUSY timeout and a held key during the second RAM write.
    now = UINT32_MAX - 1000;
    for (unsigned fault = 0; fault < 3; ++fault) {
        assert(panel.flush(fb, 296, 128, false, core::RefreshMode::kPartialRect, {0, 0, 8, 8}));
        if (fault == 0) {
            assert(panel.pollComplete());
            now += 2499;
            panel.tickIdle(now);
            assert(!panel.isBusy() && panel.boosterActive());
            panel.tickIdle(++now);
            assert(panel.isBusy() && SPI.updateCtrl == 0x83);
        }
        busy = fault != 2;
        held[0] = !busy;
        now += (fault == 0 ? 1000 : fault == 1 ? 4000 : 6000) - 1;
        assert(!panel.pollComplete());
        ++now;
        assert(panel.pollComplete() && !panel.isBusy() && panel.consumeCompleteError());
        assert(!panel.consumeCompleteError() && panel.timeouts() == fault + 1);
        assert(bus.mode() == drivers::BusMode::kIdle && !panel.boosterActive());
        busy = held[0] = false;
        assert(panel.flush(fb, 296, 128, false, core::RefreshMode::kPartialRect, {0, 0, 8, 8}));
        assert(SPI.updateCtrl == 0xC7 && SPI.ram.size() == sizeof(fb));
        assert(panel.pollComplete());
    }
}

void testStorage() {
    drivers::BusManager bus;
    bus.init();
    vfs::MountTable vfs;
    drivers::VfsSd sd(bus);
    const auto before = SPI.transactions;
    held[5] = true;
    assert(sd.configure(vfs, false, board::kSdFreqHighHz, true));
    sd.refresh();
    sd.refreshStorageStats();
    assert(!vfs.exists("/mnt/mmcblk0p1/book") && !vfs.sdStorage());
    assert(sd.configure(vfs, true, board::kSdFreqHighHz, true));
    assert(sd.tableState() == core::SdTableState::kUnprobed);
    assert(!sd.partitionCount() && !sd.isMounted() && !sd.anyMounted() && !sd.mountHz());
    assert(!vfs.isMounted("/mnt/mmcblk0p1"));
    assert(!vfs.exists("/mnt/mmcblk0p1/book"));  // Bus busy, next access can retry.
    held[5] = false;
    assert(sd.tableState() == core::SdTableState::kUnprobed);
    for (const char* path : {"/books/book", "/fonts/font", "/mnt/sd/book", "/mnt/mmcblk0p0",
                             "/mnt/mmcblk0p1x", "/mnt/mmcblk0p1/../books/book"}) {
        assert(!vfs.exists(path));
    }
    sd.finishReads();
    assert(SPI.transactions == before && SdSpiCard::readSectorCalls == 0 && FatVolume::beginCalls == 0);
    const char* vpath = "/mnt/mmcblk0p1/book";
    const char* rel = "/book";
    files[rel] = "original";
    assert(vfs.exists("//mnt/./mmcblk0p1/book"));
    assert(sd.tableState() == core::SdTableState::kReady);
    assert(sd.partitionCount() == 1u && sd.anyMounted() && sd.isMounted());
    core::PartitionInfo info{};
    assert(sd.partitionAt(0, info) && info.number == 1u);
    assert(std::strcmp(info.path, "/mnt/mmcblk0p1") == 0);
    assert(std::strcmp(info.label, "TESTVOL") == 0);
    assert(info.state == core::PartitionState::kMounted && info.totalBytes == 1000u * 512u);
    assert(info.freeBytes == 0u);
    assert(FatVolume::freeClusterCountCalls == 0u);  // Mounting must not scan the FAT table.
    assert(vfs.isMounted("/mnt/mmcblk0p1"));
    const uint32_t initialVolumeBegins = FatVolume::beginCalls;
    const uint32_t readsBeforeRefresh = SdSpiCard::readSectorCalls;
    assert(initialVolumeBegins == 1 && SdSpiCard::readCidCalls == 1);
    assert(sd.configure(vfs, true, board::kSdFreqHighHz, true));
    for (unsigned i = 0; i < 8; ++i) {
        assert(sd.ensureLoaded() && vfs.exists(vpath));
        assert(!vfs.exists("/mnt/mmcblk0p2/book"));
    }
    assert(SdSpiCard::readCidCalls == 1);
    sd.refresh();
    assert(SdSpiCard::readCidCalls == 2);
    assert(FatVolume::beginCalls == initialVolumeBegins);
    assert(SdSpiCard::readSectorCalls == readsBeforeRefresh);  // CID fast path avoids sector re-scan
    assert(sd.anyMounted());

    // Free-space statistics are computed lazily once and cached until a mutation.
    sd.refreshStorageStats();
    assert(FatVolume::freeClusterCountCalls == 1u);
    assert(sd.partitionAt(0, info) && info.freeBytes == 500u * 512u);
    sd.refreshStorageStats();
    assert(FatVolume::freeClusterCountCalls == 1u);
    const core::StorageStats stats = vfs.storageStats("/mnt/mmcblk0p1");
    assert(stats.mounted && stats.totalBytes == 1000u * 512u &&
           stats.usedBytes == 500u * 512u);
    assert(FatVolume::freeClusterCountCalls == 1u);

    // A shared key may deny a configuration change. Retry the same requested
    // frequency after release instead of treating the denied request as applied.
    held[5] = true;
    assert(!sd.configure(vfs, true, board::kSdFreqMidHz, true));
    assert(SdSpiConfig::lastFrequencyHz == board::kSdFreqHighHz);
    held[5] = false;
    assert(sd.configure(vfs, true, board::kSdFreqMidHz, true));
    assert(sd.tableState() == core::SdTableState::kUnprobed && !vfs.isMounted("/mnt/mmcblk0p1"));
    assert(SdSpiConfig::lastFrequencyHz == board::kSdFreqHighHz);
    uint8_t buf[16] = {1};
    assert(vfs.readAt(vpath, 0, buf, sizeof(buf)) == 8u && sd.isMounted());
    assert(SdSpiConfig::lastFrequencyHz == board::kSdFreqMidHz);
    assert(sd.anyMounted());

    assert(std::memcmp(buf, "original", 8u) == 0);
    assert(!vfs.openWriteStream(vpath));
    const auto beforeTransfer = SdSpiCard::readCidCalls;
    sd.setReadOnly(false);
    assert(SdSpiCard::readCidCalls == beforeTransfer);
    held[5] = true;
    assert(!vfs.openWriteStream(vpath));
    held[5] = false;
    for (bool commit : {false, true}) {
        auto* stream = vfs.openWriteStream(vpath);
        assert(stream && stream->write(buf, sizeof(buf)));
        sd.refresh();
        assert(!sd.configure(vfs, false, board::kSdFreqMidHz, true));
        assert(SdSpiCard::readCidCalls == beforeTransfer + 1 && !sd.isReadOnly());
        held[5] = true;
        if (commit) assert(!stream->commit());
        else stream->abort();
        assert(FatFile::handles == 1 && !vfs.openWriteStream(vpath));
        held[5] = false;
        sd.retryPendingAbort();
        assert(FatFile::handles == 0 && files.size() == 1 && files.at(rel) == "original");
    }
    auto* cancelled = vfs.openWriteStream(vpath);
    assert(cancelled);
    SDFS.failRemove = true;
    cancelled->abort();
    assert(files.count("/book.part") && !FatFile::handles);
    SDFS.failRemove = false;
    sd.retryPendingAbort();
    assert(!files.count("/book.part"));
    auto* blocked = vfs.openWriteStream(vpath);
    assert(blocked);
    held[5] = true;
    sd.setReadOnly(true);
    held[5] = false;
    sd.retryPendingAbort();
    assert(files.count("/book.part") && sd.isReadOnly());
    sd.setReadOnly(false);
    sd.retryPendingAbort();
    assert(!files.count("/book.part") && !FatFile::handles);
    assert(!vfs.writeNew(vpath, buf, sizeof(buf)));
    assert(files.size() == 1 && files.at(rel) == "original" && !FatFile::handles);
    // Reproduce the A7 adapter rejecting a single large synchronous write.
    const std::string record(1104, 'x');
    FatFile::maxWrite = 256;
    assert(vfs.writeNew("/mnt/mmcblk0p1/new", reinterpret_cast<const uint8_t*>(record.data()), record.size()));
    assert(files.at("/new") == record && !FatFile::handles);
    FatFile::maxWrite = SIZE_MAX;
    assert(vfs.remove("/mnt/mmcblk0p1/new"));
    for (bool* fault : {&FatFile::full, &FatFile::failSync, &FatFile::failClose, &SDFS.failPublish}) {
        *fault = true;
        assert(!vfs.writeAll(vpath, buf, sizeof(buf)));
        assert(files.size() == 1 && files.at(rel) == "original" && !FatFile::handles);
        *fault = false;
    }
    for (auto name : {"/book.part", "/book.old"}) {
        files[name] = "other";
        assert(!vfs.writeAll(vpath, buf, sizeof(buf)));
        assert(files.at(name) == "other" && files.at(rel) == "original");
        files.erase(name);
    }
    SDFS.failPublish = SDFS.failRollback = true;
    assert(!vfs.writeAll(vpath, buf, sizeof(buf)));
    assert(files.size() == 1 && files.at("/book.old") == "original");
    SDFS.failPublish = SDFS.failRollback = false;
    assert(SDFS.rename("/book.old", rel));
    assert(vfs.writeAll(vpath, buf, sizeof(buf)));
    assert(files.size() == 1 && files.at(rel).size() == sizeof(buf));
    // Stream uploads can bypass leftovers without sacrificing a possible
    // recovery copy. Ordinary writeAll above still rejects a name collision.
    files["/book.part"] = "partial";
    files["/book.old"] = "backup";
    files["/book.1.old"] = "another";
    const String previous = files.at(rel);
    for (bool fail : {true, false}) {
        auto* upload = vfs.openWriteStream(vpath);
        assert(upload && files.count("/book.2.part") && upload->write(buf, 4));
        SDFS.failPublish = fail;
        assert(upload->commit() == !fail);
        SDFS.failPublish = false;
        assert(files.size() == 4 && files.at(rel) == (fail ? previous : "orig"));
        assert(files.at("/book.part") == "partial" && files.at("/book.old") == "backup");
        assert(files.at("/book.1.old") == "another" && !FatFile::handles);
    }
    files["/book.2.part"] = "last";
    const auto occupied = files;
    assert(!vfs.openWriteStream(vpath) && files == occupied && !FatFile::handles);
    files.erase("/book.part");
    files.erase("/book.old");
    files.erase("/book.1.old");
    files.erase("/book.2.part");

    // Keep one write borrow in this generation; readers must never see a prefix.
    const uint32_t streamGen = vfs.generation();
    const uint8_t chunks[] = {0x11, 0x00, 'a', 'b', 'c', 0xff, 0x22, 0x33, 0x44};
    const std::string streamed(reinterpret_cast<const char*>(chunks), sizeof(chunks));
    auto expectPublished = [&](const std::string& want) {
        uint8_t out[64]{};
        assert(vfs.readAt(vpath, 0, out, sizeof(out)) == want.size());
        assert(std::memcmp(out, want.data(), want.size()) == 0);
        sd.finishReads();
        assert(vfs.generation() == streamGen && bus.mode() == drivers::BusMode::kIdle);
    };
    auto firstChunk = [&]() {
        auto* stream = vfs.openWriteStream(vpath);
        assert(stream && stream->write(chunks, 4));
        assert(!vfs.openWriteStream("/mnt/mmcblk0p1/other"));
        expectPublished("orig");
        assert(FatFile::handles == 1);
        return stream;
    };
    auto secondChunk = [&](core::IStreamWriter* stream) {
        return stream->write(chunks + 4, sizeof(chunks) - 4);
    };
    auto expectUnchanged = [&]() {
        assert(files.size() == 1 && files.count(rel) && !FatFile::handles);
        expectPublished("orig");
    };
    for (bool full : {true, false}) {
        auto* stream = firstChunk();
        FatFile::full = full;
        FatFile::maxWrite = full ? SIZE_MAX : 2;
        assert(!secondChunk(stream));
        FatFile::full = false;
        FatFile::maxWrite = SIZE_MAX;
        stream->abort();
        expectUnchanged();
    }
    // Cancellation and all pre-publication failures must leave the old file in place.
    for (bool* fault : {static_cast<bool*>(nullptr), &FatFile::failSync, &FatFile::failClose, &SDFS.failPublish}) {
        auto* stream = firstChunk();
        assert(secondChunk(stream));
        expectPublished("orig");
        if (fault) {
            *fault = true;
            assert(!stream->commit());
            *fault = false;
        } else {
            stream->abort();
        }
        expectUnchanged();
    }
    auto* stream = firstChunk();
    assert(secondChunk(stream) && stream->commit());
    assert(files.size() == 1 && !FatFile::handles);
    expectPublished(streamed);

    // Cleanup can fail AFTER the rename. The outcome is uncertain, not cancelled:
    // read back before retrying and preserve the recovery copy.
    stream = vfs.openWriteStream(vpath);
    assert(stream && stream->write(buf, 2) && stream->write(buf + 2, 2));
    SDFS.failRemove = true;
    assert(!stream->commit());
    SDFS.failRemove = false;
    assert(!FatFile::handles && files.size() == 2 && files.at("/book.old") == streamed);
    expectPublished("orig");
    files.erase("/book.old");

    // The second entry is an OEM 8.3 name without an LFN. It cannot be
    // reopened as a UTF-8 string. Neither delete nor overwrite may touch /book.
    const char* rawName = "/\xb2\xe2\xca\xd4.txt";
    const char* decodedPath = "/mnt/mmcblk0p1/测试.txt";
    files[rawName] = "legacy";
    assert(vfs.exists(decodedPath));
    SDFS.failRemove = true;
    assert(!vfs.remove(decodedPath) && files.at(rawName) == "legacy" && !FatFile::handles);
    SDFS.failRemove = false;
    assert(vfs.remove(decodedPath) && !files.count(rawName));
    files[rawName] = "legacy";
    assert(vfs.rename(decodedPath, "/mnt/mmcblk0p1/renamed.txt"));
    assert(!files.count(rawName) && files.at("/renamed.txt") == "legacy");
    assert(vfs.remove("/mnt/mmcblk0p1/renamed.txt"));
    files[rawName] = "legacy";
    auto* replacement = vfs.openWriteStream(decodedPath);
    assert(replacement && replacement->write(buf, 3) && replacement->commit());
    assert(!files.count(rawName) && files.at("/测试.txt") == "ori");
    assert(vfs.remove(decodedPath) && files.size() == 1 && files.at(rel) == "orig");
    assert(!FatFile::handles && bus.mode() == drivers::BusMode::kIdle);

    // Writes invalidate cached free stats without rescanning FAT on commit.
    assert(FatVolume::freeClusterCountCalls == 1u);
    sd.refreshStorageStats();
    assert(FatVolume::freeClusterCountCalls == 2u);
    sd.refreshStorageStats();
    assert(FatVolume::freeClusterCountCalls == 2u);
    SPI.present = false;
    assert(vfs.readAt(vpath, 0, buf, sizeof(buf)) == 0 && !sd.anyMounted());
    assert(sd.partitionCount() == 0 && !sd.partitionAt(0, info));
    assert(bus.mode() == drivers::BusMode::kIdle);
    sd.refresh();
    assert(sd.tableState() == core::SdTableState::kNoCard);
    const auto empty = SPI.transactions;
    for (unsigned i = 0; i < 8; ++i) {
        sd.refreshStorageStats();
        assert(!vfs.exists(vpath) && !sd.ensureLoaded());
    }
    assert(SPI.transactions == empty && !sd.mountHz());
    SPI.present = true;
    sd.refresh();
    assert(sd.tableState() == core::SdTableState::kReady && sd.anyMounted());
    const auto beforeSwap = FatVolume::beginCalls;
    ++SdSpiCard::cardId;
    sd.refresh();
    assert(sd.anyMounted() && FatVolume::beginCalls == beforeSwap + 1);
    assert(sd.configure(vfs, false, board::kSdFreqMidHz, true));
    assert(!sd.anyMounted() && !vfs.sdStorage() && !vfs.exists(vpath));
    assert(sd.end() && !sd.anyMounted());

    // A genuinely empty slot needs one bounded CMD0 transaction, even when
    // several independent consumers need the same missing partition.
    SPI.present = false;
    const auto beforeEmptyBoot = SPI.transactions;
    assert(sd.configure(vfs, true, board::kSdFreqHighHz, true));
    sd.setReadOnly(false);
    assert(SPI.transactions == beforeEmptyBoot);
    assert(!vfs.storageStats("/mnt/mmcblk0p1").mounted);
    assert(!vfs.openWriteStream(vpath));
    sd.refreshStorageStats();
    assert(sd.tableState() == core::SdTableState::kNoCard);
    assert(SPI.transactions == beforeEmptyBoot + 1);
    SPI.present = true;
    sd.setReadOnly(true);
    sd.setReadOnly(false);
    assert(SPI.transactions == beforeEmptyBoot + 1);
    assert(vfs.exists(vpath) && !vfs.isReadOnly("/mnt/mmcblk0p1"));
    assert(SPI.transactions == beforeEmptyBoot + 2);
    held[5] = true;
    assert(!sd.end() && sd.anyMounted());
    held[5] = false;
    assert(sd.end() && !vfs.sdStorage() && !vfs.isMounted("/mnt/mmcblk0p1"));

    // FAT32 FSInfo O(1) fast path avoids full FAT scan until a local write dirties FSInfo.
    SdSpiCard::fat32Mode = true;
    SdSpiCard::fsInfoFreeClusters = 700u;
    const uint32_t fatScansBefore = FatVolume::freeClusterCountCalls;
    drivers::VfsSd sd32(bus);
    assert(sd32.configure(vfs, true, board::kSdFreqHighHz, true));
    assert(sd32.tableState() == core::SdTableState::kUnprobed);
    sd32.refreshStorageStats();
    assert(sd32.tableState() == core::SdTableState::kReady && sd32.anyMounted());
    assert(FatVolume::freeClusterCountCalls == fatScansBefore);
    sd32.refreshStorageStats();
    assert(FatVolume::freeClusterCountCalls == fatScansBefore);  // Resolved from FSInfo sector
    assert(sd32.partitionAt(0, info) && info.freeBytes == 700u * 512u);
    sd32.setReadOnly(false);
    assert(vfs.writeAll(vpath, buf, sizeof(buf)));
    sd32.refreshStorageStats();
    assert(FatVolume::freeClusterCountCalls == fatScansBefore + 1u);  // Dirty FSInfo falls back to FAT scan
    assert(sd32.partitionAt(0, info) && info.freeBytes == 500u * 512u);
    assert(sd32.end() && !sd32.anyMounted());
    SdSpiCard::fat32Mode = false;
}

void testStaDisconnect() {
    using Mode = net::WifiManager::Mode;
    net::WifiManager manager;
    constexpr uint32_t start = UINT32_MAX - 100;
    manager.start("test", "", start);
    WiFi.connected = true;
    assert(manager.tick(start) && manager.mode() == Mode::kSta);
    assert(std::strcmp(manager.ip(), "192.168.1.42") == 0);
    WiFi.connected = false;
    assert(manager.tick(start + 1) && manager.mode() == Mode::kStaConnecting);
    assert(!manager.ip()[0]);
    WiFi.connected = true;
    assert(manager.tick(start + 2) && manager.mode() == Mode::kSta);
    WiFi.connected = false;
    assert(manager.tick(start + 3));
    const uint32_t deadline = start + 3 + net::WifiManager::kStaTimeoutMs;
    assert(!manager.tick(deadline - 1));
    assert(manager.tick(deadline) && manager.mode() == Mode::kAp);
    assert(std::strcmp(manager.ip(), "192.168.4.1") == 0);
    manager.stop();
    assert(manager.mode() == Mode::kOff && !manager.ip()[0]);
    WiFi.apAvailable = false;
    manager.start("test", "", 0);
    assert(manager.tick(net::WifiManager::kStaTimeoutMs) && manager.mode() == Mode::kOff);
}

int main() {
    testStaDisconnect();
    testKeys();
    testRtc();
    testPanel();
    testPanelWindowsAndRecovery();
    testStorage();
    std::puts("PASS keys, RTC, panel, SD, Wi-Fi");
}
