#include <unity.h>

#include <cstring>
#include <type_traits>

#include "api_contract_generated.h"
#include "config_generated.h"
#include "emergency_font.h"
#include "resource_budget.h"

namespace {
// Static instance verifies zero-initialized .bss compatibility (ADR-0011).
services::Config gStaticConfig;
}  // namespace

void setUp() {}
void tearDown() {}

void test_config_bss_and_defaults() {
    // Verify static Config begins all-zero before configInitDefaults.
    const auto* raw = reinterpret_cast<const uint8_t*>(&gStaticConfig);
    uint32_t nonZero = 0;
    for (size_t i = 0; i < sizeof(gStaticConfig); ++i) {
        if (raw[i] != 0u) ++nonZero;
    }
    TEST_ASSERT_EQUAL_UINT32(0u, nonZero);
    TEST_ASSERT_TRUE(std::is_trivially_copyable<services::Config>::value);
    TEST_ASSERT_TRUE(std::is_standard_layout<services::Config>::value);

    services::configInitDefaults(gStaticConfig);
    TEST_ASSERT_EQUAL_UINT16(5u, services::kConfigSchemaVersion);
    TEST_ASSERT_EQUAL_UINT8(12u, gStaticConfig.readingFontSizePx);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::LayoutPreset::kStandard), gStaticConfig.readingLayout);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::Orientation::kLandscape), gStaticConfig.readingOrientation);
    TEST_ASSERT_TRUE(gStaticConfig.kinsokuEnabled);
    TEST_ASSERT_TRUE(gStaticConfig.asciiWordWrapEnabled);
    TEST_ASSERT_TRUE(gStaticConfig.readerStatusBarEnabled);
    TEST_ASSERT_EQUAL_UINT16(10u, gStaticConfig.fullCleanIntervalPages);
    TEST_ASSERT_FALSE(gStaticConfig.invertDisplayEnabled);
    TEST_ASSERT_FALSE(gStaticConfig.displayFlippedEnabled);
    TEST_ASSERT_EQUAL_UINT32(772u, static_cast<uint32_t>(sizeof(services::Config)));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::StartupScreen::kLauncher), gStaticConfig.startupScreen);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::StandbyMode::kProgressCard), gStaticConfig.standbyMode);
    TEST_ASSERT_EQUAL_UINT16(10u, gStaticConfig.autoSleepMinutes);
    TEST_ASSERT_TRUE(gStaticConfig.lowPowerIdleEnabled);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::LocaleId::kZhCn), gStaticConfig.locale);
    TEST_ASSERT_EQUAL_INT16(0, gStaticConfig.utcOffsetMinutes);
    TEST_ASSERT_EQUAL_STRING("", gStaticConfig.wifiSsid);
    TEST_ASSERT_EQUAL_STRING("", gStaticConfig.readingFontPath);
    TEST_ASSERT_EQUAL_STRING("", gStaticConfig.uiFontPath);
    TEST_ASSERT_EQUAL_STRING("", gStaticConfig.lastBookPath);
    TEST_ASSERT_EQUAL_UINT32(0u, gStaticConfig.lastBookOffset);
    TEST_ASSERT_TRUE(gStaticConfig.sdEnabled);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::SdMaxFrequency::k4MHz), gStaticConfig.sdMaxFrequency);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::FileManagerMode::kSimple),
                            gStaticConfig.fileManagerMode);
    TEST_ASSERT_FALSE(gStaticConfig.showSystemFilesEnabled);
}

void test_config_readback_validates_every_field_without_a_destination() {
    services::Config cfg{};
    services::configInitDefaults(cfg);
    char value[160];
    const char* samples[] = {"", "true", "0", "-1", "101", "4294967295", "4294967296", "bad\nline"};
    for (size_t i = 0; i < services::configFieldCount(); ++i) {
        TEST_ASSERT_TRUE(services::configFormatField(cfg, i, value, sizeof(value)));
        TEST_ASSERT_TRUE(services::configParseField(nullptr, i, value));
        for (const char* sample : samples) {
            auto copy = cfg;
            const bool accepted = services::configParseField(copy, i, sample);
            TEST_ASSERT_EQUAL(accepted, services::configParseField(nullptr, i, sample));
        }
    }
    TEST_ASSERT_FALSE(services::configParseField(nullptr, services::configFieldCount(), "0"));
    TEST_ASSERT_FALSE(services::configParseField(nullptr, 0, nullptr));
}

void test_config_parse_format_and_validation() {
    services::Config cfg{};
    services::configInitDefaults(cfg);
    char buf[128] = {};

    // Allowed discrete font sizes
    const size_t fontIdx = services::findConfigField("readingFontSizePx");
    TEST_ASSERT_LESS_THAN_UINT(services::configFieldCount(), fontIdx);
    TEST_ASSERT_EQUAL_UINT(fontIdx, services::findLegacyConfigField("fontPixelSize"));
    TEST_ASSERT_EQUAL_UINT(services::configFieldCount(), services::findLegacyConfigField("unknownLegacy"));
    TEST_ASSERT_TRUE(services::configParseField(cfg, fontIdx, "16"));
    TEST_ASSERT_EQUAL_UINT8(16u, cfg.readingFontSizePx);
    TEST_ASSERT_FALSE(services::configParseField(cfg, fontIdx, "15"));
    TEST_ASSERT_FALSE(services::configParseField(cfg, fontIdx, "25"));
    TEST_ASSERT_TRUE(services::configFormatField(cfg, fontIdx, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("16", buf);

    // Reading and UI font paths are independent text fields.
    const size_t readerFontIdx = services::findConfigField("readingFontPath");
    const size_t uiFontIdx = services::findConfigField("uiFontPath");
    TEST_ASSERT_TRUE(readerFontIdx < services::configFieldCount());
    TEST_ASSERT_TRUE(uiFontIdx < services::configFieldCount());
    TEST_ASSERT_NOT_EQUAL_UINT(readerFontIdx, uiFontIdx);
    TEST_ASSERT_TRUE(services::configParseField(cfg, readerFontIdx, "/fonts/read.rfnt"));
    TEST_ASSERT_TRUE(services::configParseField(cfg, uiFontIdx, "/fonts/ui.rfnt"));
    TEST_ASSERT_EQUAL_STRING("/fonts/read.rfnt", cfg.readingFontPath);
    TEST_ASSERT_EQUAL_STRING("/fonts/ui.rfnt", cfg.uiFontPath);

    // Choice round-trip
    const size_t standbyIdx = services::findConfigField("standbyMode");
    TEST_ASSERT_TRUE(services::configParseField(cfg, standbyIdx, "memo_slip"));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::StandbyMode::kMemoSlip), cfg.standbyMode);
    TEST_ASSERT_FALSE(services::configParseField(cfg, standbyIdx, "unknown_mode"));
    TEST_ASSERT_TRUE(services::configFormatField(cfg, standbyIdx, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("memo_slip", buf);

    // Signed integer bounds
    const size_t tzIdx = services::findConfigField("utcOffsetMinutes");
    TEST_ASSERT_TRUE(services::configParseField(cfg, tzIdx, "480"));
    TEST_ASSERT_EQUAL_INT16(480, cfg.utcOffsetMinutes);
    TEST_ASSERT_TRUE(services::configParseField(cfg, tzIdx, "-300"));
    TEST_ASSERT_EQUAL_INT16(-300, cfg.utcOffsetMinutes);
    TEST_ASSERT_FALSE(services::configParseField(cfg, tzIdx, "900"));
    TEST_ASSERT_FALSE(services::configParseField(cfg, tzIdx, "-900"));

    // Bool parsing
    const size_t barIdx = services::findConfigField("readerStatusBarEnabled");
    TEST_ASSERT_TRUE(services::configParseField(cfg, barIdx, "false"));
    TEST_ASSERT_FALSE(cfg.readerStatusBarEnabled);
    TEST_ASSERT_TRUE(services::configParseField(cfg, barIdx, "1"));
    TEST_ASSERT_TRUE(cfg.readerStatusBarEnabled);
    TEST_ASSERT_FALSE(services::configParseField(cfg, barIdx, "yes"));

    // Text capacity & newline injection protection
    const size_t autoConnectIdx = services::findConfigField("wifiAutoConnectEnabled");
    TEST_ASSERT_TRUE(services::configParseField(cfg, autoConnectIdx, "false"));
    TEST_ASSERT_FALSE(cfg.wifiAutoConnectEnabled);
    TEST_ASSERT_TRUE(services::configParseField(cfg, autoConnectIdx, "true"));
    TEST_ASSERT_TRUE(cfg.wifiAutoConnectEnabled);
    const size_t ssidIdx = services::findConfigField("wifiSsid");
    TEST_ASSERT_TRUE(services::configParseField(cfg, ssidIdx, "InkSlip-AP"));
    TEST_ASSERT_EQUAL_STRING("InkSlip-AP", cfg.wifiSsid);
    TEST_ASSERT_FALSE(services::configParseField(cfg, ssidIdx, "bad\nline"));
    TEST_ASSERT_FALSE(services::configParseField(cfg, ssidIdx, "bad\rline"));
    TEST_ASSERT_FALSE(services::configParseField(cfg, ssidIdx, "012345678901234567890123456789012"));  // 33 chars

    // Preserve locale, network credentials and last book on reset
    const size_t localeIdx = services::findConfigField("locale");
    const size_t bookIdx = services::findConfigField("lastBookPath");
    const size_t offIdx = services::findConfigField("lastBookOffset");
    TEST_ASSERT_TRUE(services::configParseField(cfg, localeIdx, "en"));
    TEST_ASSERT_TRUE(services::configParseField(cfg, bookIdx, "/mnt/mmcblk0p1/books/demo.txt"));
    TEST_ASSERT_TRUE(services::configParseField(cfg, offIdx, "4096"));
    services::configInitDefaults(cfg, true);
    TEST_ASSERT_EQUAL_UINT8(12u, cfg.readingFontSizePx);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::LocaleId::kEn), cfg.locale);
    TEST_ASSERT_EQUAL_STRING("InkSlip-AP", cfg.wifiSsid);
    TEST_ASSERT_EQUAL_STRING("/mnt/mmcblk0p1/books/demo.txt", cfg.lastBookPath);
    TEST_ASSERT_EQUAL_UINT32(4096u, cfg.lastBookOffset);

    // Full reset clears preserved fields too
    services::configInitDefaults(cfg, false);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::LocaleId::kZhCn), cfg.locale);
    TEST_ASSERT_EQUAL_STRING("", cfg.wifiSsid);
    TEST_ASSERT_EQUAL_STRING("", cfg.lastBookPath);
    TEST_ASSERT_EQUAL_UINT32(0u, cfg.lastBookOffset);
}

void test_api_contract_constants() {
    TEST_ASSERT_EQUAL_UINT8(2u, api::kApiVersion);
    TEST_ASSERT_EQUAL_STRING("X-Reader", api::kHeaderCsrf);
    TEST_ASSERT_EQUAL_STRING("X-Reader-Token", api::kHeaderAuthToken);
    TEST_ASSERT_EQUAL_STRING("/etc/config.cfg", api::kVfsConfigPath);
    TEST_ASSERT_EQUAL_STRING("/usr/fonts", api::kVfsSystemFontsDir);
    TEST_ASSERT_EQUAL_UINT(2u, api::kUserVfsRootCount);
    TEST_ASSERT_EQUAL_STRING("/mnt/mmcblk0p", api::kVfsSdPartitionPrefix);
    TEST_ASSERT_EQUAL_UINT(3u, api::kProtectedVfsRootCount);
}

void test_rom_font_reconstructs_repeated_and_unique_columns() {
    // Rows from the original Fusion Pixel glyphs, before split-column storage.
    // These cover two new sides, repeated left, repeated right and both repeated.
    struct Sample { uint16_t cp; uint16_t rows[11]; };
    const Sample cases[] = {
        {0x4E2D, {0x020, 0x020, 0x7ff, 0x421, 0x421, 0x421, 0x7ff, 0x020, 0x020, 0x020, 0x020}},
        {0x4ED6, {0x108, 0x148, 0x24b, 0x25d, 0x6e9, 0x249, 0x24b, 0x248, 0x241, 0x241, 0x23f}},
        {0x5730, {0x208, 0x248, 0x24b, 0x75d, 0x2e9, 0x249, 0x24b, 0x348, 0x641, 0x041, 0x03f}},
        {0x60C5, {0x108, 0x13e, 0x508, 0x5be, 0x508, 0x57f, 0x122, 0x13e, 0x122, 0x13e, 0x122}},
    };
    gfx::EmergencyFont font;
    gfx::GlyphMetrics gm{};
    uint8_t scratch[24];
    for (const auto& sample : cases) {
        std::memset(scratch, 0xff, sizeof(scratch));
        TEST_ASSERT_FALSE(font.loadGlyph(sample.cp, gm, scratch, 23));
        TEST_ASSERT_EQUAL_HEX8(0xff, scratch[0]);
        TEST_ASSERT_TRUE(font.loadGlyph(sample.cp, gm, scratch, 24));
        TEST_ASSERT_EQUAL_UINT8(12, gm.width);
        TEST_ASSERT_EQUAL_UINT8(12, gm.height);
        TEST_ASSERT_EQUAL_UINT8(12, gm.advanceX);
        TEST_ASSERT_EQUAL_INT8(0, gm.offsetY);
        TEST_ASSERT_EQUAL_UINT8(0, scratch[0] | scratch[1]);
        for (unsigned y = 0; y < 11; ++y) {
            const uint16_t ink = (uint16_t(scratch[2 + 2*y]) << 8) | scratch[3 + 2*y];
            TEST_ASSERT_EQUAL_HEX16(sample.rows[y] << 5, ink);
        }
    }
}

void test_emergency_font_budget_and_glyphs() {
    gfx::EmergencyFont font;
    TEST_ASSERT_EQUAL_UINT8(12u, font.pixelSize());
    TEST_ASSERT_EQUAL_UINT8(14u, font.lineHeight());
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(9000u, gfx::EmergencyFont::glyphCount());
    // ADR-0040: Embedded standard CJK ROM font stays strictly under 160 KB PROGMEM (0 B RAM).
    TEST_ASSERT_LESS_THAN_UINT32(163840u, gfx::EmergencyFont::storageBytes());

    uint8_t scratch[32] = {};
    gfx::GlyphMetrics gm{};

    // Every printable ASCII character must exist with 6 px advance.
    for (uint32_t cp = 0x20u; cp <= 0x7Eu; ++cp) {
        uint8_t adv = 0;
        TEST_ASSERT_TRUE(font.measureAdvance(cp, adv));
        TEST_ASSERT_EQUAL_UINT8(6u, adv);
        TEST_ASSERT_TRUE(font.loadGlyph(cp, gm, scratch, sizeof(scratch)));
        TEST_ASSERT_EQUAL_UINT8(6u, gm.advanceX);
    }

    // Core CJK UI glyphs must exist (e.g. 配/对/码/外/置/字/库/设).
    const uint32_t uiCjk[] = {0x914Du, 0x5BF9u, 0x7801u, 0x5916u, 0x7F6Eu, 0x5B57u, 0x5E93u, 0x8BBEu};
    for (uint32_t cp : uiCjk) {
        uint8_t adv = 0;
        TEST_ASSERT_TRUE(font.measureAdvance(cp, adv));
        TEST_ASSERT_EQUAL_UINT8(12u, adv);
        TEST_ASSERT_TRUE(font.loadGlyph(cp, gm, scratch, sizeof(scratch)));
        TEST_ASSERT_EQUAL_UINT8(12u, gm.width);
        TEST_ASSERT_NOT_NULL(gm.bitmap);
        bool hasInk = false;
        for (size_t i = 0; i < 24u; ++i) {
            if (gm.bitmap[i] != 0u) {
                hasInk = true;
                break;
            }
        }
        TEST_ASSERT_TRUE(hasInk);
    }

    // Both column references for 堆 cross a word boundary in the standard and minimal sets.
    const uint8_t expected[] = {
        0x00, 0x00, 0x45, 0x00, 0x44, 0x80, 0x4F, 0xE0, 0xE8, 0x80, 0x5F, 0xE0,
        0x48, 0x80, 0x48, 0x80, 0x6F, 0xE0, 0xC8, 0x80, 0x08, 0x80, 0x0F, 0xE0,
    };
    TEST_ASSERT_TRUE(font.loadGlyph(0x5806u, gm, scratch, sizeof(expected)));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, gm.bitmap, sizeof(expected));

    // Degree sign U+00B0 (used by temperature unit "°C") must be embedded.
    uint8_t degAdv = 0;
    TEST_ASSERT_TRUE(font.measureAdvance(0x00B0u, degAdv));
    TEST_ASSERT_EQUAL_UINT8(6u, degAdv);

    // Common CJK reading glyphs and Sarasa SC fallback glyphs must be embedded directly in ROM.
    const uint32_t romExtra[] = {0x58A8u, 0x7B3Au, 0x2713u, 0x2717u, 0x20ACu, 0x3447u};  // 墨 笺 ✓ ✗ € 㑇
    for (uint32_t cp : romExtra) {
        uint8_t adv = 0;
        TEST_ASSERT_TRUE(font.measureAdvance(cp, adv));
        TEST_ASSERT_TRUE(font.loadGlyph(cp, gm, scratch, sizeof(scratch)));
        TEST_ASSERT_NOT_NULL(gm.bitmap);
        bool hasInk = false;
        const size_t bytes = static_cast<size_t>((gm.width + 7u) / 8u) * gm.height;
        for (size_t i = 0; i < bytes; ++i) {
            if (gm.bitmap[i] != 0u) {
                hasInk = true;
                break;
            }
        }
        TEST_ASSERT_TRUE(hasInk);
    }

    // Private-use codepoint must not be embedded in ROM font.
    uint8_t missingAdv = 0;
    TEST_ASSERT_FALSE(font.measureAdvance(0xE000u, missingAdv));
}

void test_active_capability_profile_uses_baseline_for_native() {
    TEST_ASSERT_EQUAL_UINT8(
        static_cast<uint8_t>(core::CapabilityProfile::kBaseline8266),
        static_cast<uint8_t>(core::kActiveCapabilityProfile));
    TEST_ASSERT_EQUAL_UINT32(53248u, core::kActiveProfileBudget.staticRamCeilingBytes);
    TEST_ASSERT_EQUAL_UINT16(4736u, core::kActiveProfileBudget.maxFramebufferBytes);
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_config_bss_and_defaults);
    RUN_TEST(test_config_readback_validates_every_field_without_a_destination);
    RUN_TEST(test_config_parse_format_and_validation);
    RUN_TEST(test_api_contract_constants);
    RUN_TEST(test_rom_font_reconstructs_repeated_and_unique_columns);
    RUN_TEST(test_emergency_font_budget_and_glyphs);
    RUN_TEST(test_active_capability_profile_uses_baseline_for_native);
    return UNITY_END();
}
