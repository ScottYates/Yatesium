// Tests for the start-up beacon of the DLL blocker
// (chrome/chrome_elf/yatesium_beacon_state.{h,cc} in the patches).
//
// The beacon decides whether a piece of code that can break start-up is
// switched on. These tests are mostly about what happens when something goes
// wrong: no file, a file that cannot be opened, read or written, a file that
// was cut short or damaged, values out of range, and starts that do not get
// through. The rule that must hold in every case: the blocker is switched on
// only after a clean "enabled" beacon was read and "setup running" was
// written.
//
// Run with tests/run_tests.py. No Windows needed.

#include <stdint.h>
#include <stdio.h>

#include <limits>
#include <string>
#include <string_view>

#include "chrome/chrome_elf/yatesium_beacon_state.h"

namespace {

using yatesium::BeaconRecord;
using yatesium::kBeaconDisabled;
using yatesium::kBeaconEnabled;
using yatesium::kBeaconSetupFailed;
using yatesium::kBeaconSetupRunning;

int g_checks = 0;
int g_failures = 0;
const char* g_test = "";

void Check(bool ok, const char* expression, int line) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    printf("FAILED %s, line %d: %s\n", g_test, line, expression);
  }
}

#define CHECK_TRUE(x) Check((x), #x, __LINE__)
#define CHECK_FALSE(x) Check(!(x), "!(" #x ")", __LINE__)
#define CHECK_EQ(a, b) Check((a) == (b), #a " == " #b, __LINE__)

// A beacon kept in memory, with switches that make each step fail.
class FakeStorage : public yatesium::BeaconStorage {
 public:
  // What the "file" holds.
  std::string content;

  // Failures to inject.
  bool begin_fails = false;
  bool read_fails = false;
  // Write() stores nothing and reports failure.
  bool write_fails = false;
  // Write() stores only this many bytes. -1 stores everything.
  int write_stores_only = -1;
  // What a cut-short Write() reports.
  bool short_write_reports_success = false;

  // What happened.
  int begins = 0;
  int ends = 0;
  int reads = 0;
  int writes = 0;
  bool open = false;
  bool misuse = false;

  bool Begin() override {
    if (open) {
      misuse = true;
    }
    ++begins;
    if (begin_fails) {
      return false;
    }
    open = true;
    return true;
  }

  bool Read(std::string* bytes) override {
    if (!open) {
      misuse = true;
    }
    ++reads;
    if (read_fails) {
      return false;
    }
    *bytes = content;
    return true;
  }

  bool Write(const std::string& bytes) override {
    if (!open) {
      misuse = true;
    }
    ++writes;
    if (write_fails) {
      return false;
    }
    if (write_stores_only >= 0 &&
        static_cast<size_t>(write_stores_only) < bytes.size()) {
      content = bytes.substr(0, static_cast<size_t>(write_stores_only));
      return short_write_reports_success;
    }
    content = bytes;
    return true;
  }

  void End() override {
    if (!open) {
      misuse = true;
    }
    ++ends;
    open = false;
  }

  // True if every Begin() that succeeded was closed, and nothing was called
  // on a closed beacon.
  bool UsedCorrectly() const { return !misuse && !open; }

  void Set(uint32_t state, uint32_t failed_count, const std::string& version) {
    BeaconRecord record;
    record.state = state;
    record.failed_count = failed_count;
    record.version = version;
    content = yatesium::SerializeBeacon(record);
  }

  bool Get(BeaconRecord* record) const {
    return yatesium::ParseBeacon(content, record);
  }

  uint32_t State() const {
    BeaconRecord record;
    return Get(&record) ? record.state : 99u;
  }

  uint32_t FailedCount() const {
    BeaconRecord record;
    return Get(&record) ? record.failed_count : 99u;
  }
};

const char kVersion[] = "159.0.8154.34";

std::string ValidFile() {
  BeaconRecord record;
  record.state = kBeaconEnabled;
  record.failed_count = 0;
  record.version = kVersion;
  return yatesium::SerializeBeacon(record);
}

bool Parses(std::string_view bytes) {
  BeaconRecord record;
  return yatesium::ParseBeacon(bytes, &record);
}

// --- The file format ------------------------------------------------------

void TestRoundTrip() {
  g_test = "RoundTrip";
  const uint32_t counts[] = {0, 1, 2, 9, 10, 4294967295u};
  const std::string versions[] = {"", "1", kVersion, "1.2.3-beta_4",
                                  std::string(64, 'a')};
  for (uint32_t state = 0; state < yatesium::kBeaconStateCount; ++state) {
    for (const uint32_t count : counts) {
      for (const std::string& version : versions) {
        BeaconRecord in;
        in.state = state;
        in.failed_count = count;
        in.version = version;
        const std::string text = yatesium::SerializeBeacon(in);
        CHECK_FALSE(text.empty());
        CHECK_TRUE(text.size() <= yatesium::kBeaconMaxFileSize);
        BeaconRecord out;
        CHECK_TRUE(yatesium::ParseBeacon(text, &out));
        CHECK_EQ(out.state, state);
        CHECK_EQ(out.failed_count, count);
        CHECK_EQ(out.version, version);
      }
    }
  }
}

void TestExactText() {
  g_test = "ExactText";
  // The format is fixed. If this fails, files written by a released browser
  // are no longer read, and the format number in the first line must change.
  const std::string text = ValidFile();
  const std::string head =
      "YatesiumBeacon 1\nstate=1\nfailed_count=0\nversion=159.0.8154.34\n"
      "check=";
  CHECK_EQ(text.substr(0, head.size()), head);
  CHECK_EQ(text.size(), head.size() + 9);
  CHECK_EQ(text.back(), '\n');
}

void TestSerializeRefusesBadRecords() {
  g_test = "SerializeRefusesBadRecords";
  BeaconRecord record;
  record.state = yatesium::kBeaconStateCount;
  CHECK_TRUE(yatesium::SerializeBeacon(record).empty());
  record.state = 4000000000u;
  CHECK_TRUE(yatesium::SerializeBeacon(record).empty());

  record.state = kBeaconEnabled;
  const std::string bad_versions[] = {
      "1 2",  "1\n2", "1=2",        "1\r",        std::string(1, '\0'),
      "1/2",  "1\\2", "caf\xc3\xa9", std::string(65, '1'), "check=1",
  };
  for (const std::string& version : bad_versions) {
    record.version = version;
    CHECK_TRUE(yatesium::SerializeBeacon(record).empty());
  }
}

void TestParseRefusesCutFiles() {
  g_test = "ParseRefusesCutFiles";
  // A write that stopped part way leaves the front of the file.
  const std::string text = ValidFile();
  for (size_t length = 0; length < text.size(); ++length) {
    CHECK_FALSE(Parses(text.substr(0, length)));
  }
  // The back of the file alone.
  for (size_t start = 1; start < text.size(); ++start) {
    CHECK_FALSE(Parses(text.substr(start)));
  }
}

void TestParseRefusesEveryChangedByte() {
  g_test = "ParseRefusesEveryChangedByte";
  const std::string text = ValidFile();
  const char replacements[] = {'\0', '\n', '\r', ' ', '0', '1', '2',
                               '9',  'a',  'f',  '=', '.', '\xff'};
  for (size_t i = 0; i < text.size(); ++i) {
    for (const char replacement : replacements) {
      if (text.at(i) == replacement) {
        continue;
      }
      std::string damaged = text;
      damaged.at(i) = replacement;
      CHECK_FALSE(Parses(damaged));
    }
    // One byte missing, and one byte too many.
    std::string shorter = text;
    shorter.erase(i, 1);
    CHECK_FALSE(Parses(shorter));
    std::string longer = text;
    longer.insert(i, 1, '1');
    CHECK_FALSE(Parses(longer));
  }
}

void TestParseRefusesOldContentLeftBehind() {
  g_test = "ParseRefusesOldContentLeftBehind";
  // A shorter file written over a longer one, where the old end was not cut
  // off: the new text is followed by the tail of the old text.
  BeaconRecord long_record;
  long_record.state = kBeaconSetupRunning;
  long_record.failed_count = 4000000000u;
  long_record.version = std::string(64, '9');
  const std::string long_text = yatesium::SerializeBeacon(long_record);
  const std::string short_text = ValidFile();
  CHECK_TRUE(short_text.size() < long_text.size());
  const std::string mixed = short_text + long_text.substr(short_text.size());
  CHECK_FALSE(Parses(mixed));
  // And the other way round: the front of the new text, then the old text.
  // Where the two texts start the same, a write that stopped inside that
  // part has changed nothing, and the old file is still whole.
  int refused = 0;
  for (size_t written = 1; written < short_text.size(); ++written) {
    const std::string partly =
        short_text.substr(0, written) + long_text.substr(written);
    if (partly == long_text) {
      CHECK_TRUE(Parses(partly));
    } else {
      CHECK_FALSE(Parses(partly));
      ++refused;
    }
  }
  CHECK_TRUE(refused > 50);
}

void TestParseRefusesWrongShapes() {
  g_test = "ParseRefusesWrongShapes";
  const std::string good = ValidFile();
  CHECK_TRUE(Parses(good));

  CHECK_FALSE(Parses(""));
  CHECK_FALSE(Parses("\n"));
  CHECK_FALSE(Parses("YatesiumBeacon 1\n"));
  CHECK_FALSE(Parses(std::string(16, '\0')));
  CHECK_FALSE(Parses(std::string(1024, 'x')));
  CHECK_FALSE(Parses(good + good));
  CHECK_FALSE(Parses(good + "\n"));
  CHECK_FALSE(Parses(good + " "));
  CHECK_FALSE(Parses("\n" + good));
  CHECK_FALSE(Parses(" " + good));
  CHECK_FALSE(Parses("\xef\xbb\xbf" + good));  // A byte order mark.

  // Windows line ends, as a text editor might save them.
  std::string crlf;
  for (const char c : good) {
    if (c == '\n') {
      crlf += '\r';
    }
    crlf += c;
  }
  CHECK_FALSE(Parses(crlf));

  // Hand-made files with a checksum that is right for their content, so that
  // only the rule under test can refuse them.
  struct Case {
    const char* name;
    const char* body;
  };
  const Case cases[] = {
      {"another format number",
       "YatesiumBeacon 2\nstate=1\nfailed_count=0\nversion=1\n"},
      {"state out of range", "YatesiumBeacon 1\nstate=4\nfailed_count=0\nversion=1\n"},
      {"state huge",
       "YatesiumBeacon 1\nstate=4294967295\nfailed_count=0\nversion=1\n"},
      {"state over 32 bits",
       "YatesiumBeacon 1\nstate=4294967297\nfailed_count=0\nversion=1\n"},
      {"state negative", "YatesiumBeacon 1\nstate=-1\nfailed_count=0\nversion=1\n"},
      {"state empty", "YatesiumBeacon 1\nstate=\nfailed_count=0\nversion=1\n"},
      {"state with leading zero",
       "YatesiumBeacon 1\nstate=01\nfailed_count=0\nversion=1\n"},
      {"state with plus", "YatesiumBeacon 1\nstate=+1\nfailed_count=0\nversion=1\n"},
      {"state with space", "YatesiumBeacon 1\nstate= 1\nfailed_count=0\nversion=1\n"},
      {"state hex", "YatesiumBeacon 1\nstate=0x1\nfailed_count=0\nversion=1\n"},
      {"state a word",
       "YatesiumBeacon 1\nstate=enabled\nfailed_count=0\nversion=1\n"},
      {"count over 32 bits",
       "YatesiumBeacon 1\nstate=1\nfailed_count=4294967296\nversion=1\n"},
      {"count far too long",
       "YatesiumBeacon 1\nstate=1\nfailed_count=99999999999999999999\n"
       "version=1\n"},
      {"count negative", "YatesiumBeacon 1\nstate=1\nfailed_count=-1\nversion=1\n"},
      {"count empty", "YatesiumBeacon 1\nstate=1\nfailed_count=\nversion=1\n"},
      {"count with leading zero",
       "YatesiumBeacon 1\nstate=1\nfailed_count=00\nversion=1\n"},
      {"version with a space",
       "YatesiumBeacon 1\nstate=1\nfailed_count=0\nversion=1 2\n"},
      {"version too long",
       "YatesiumBeacon 1\nstate=1\nfailed_count=0\nversion="
       "11111111111111111111111111111111111111111111111111111111111111111\n"},
      {"lines in another order",
       "YatesiumBeacon 1\nfailed_count=0\nstate=1\nversion=1\n"},
      {"state missing", "YatesiumBeacon 1\nfailed_count=0\nversion=1\n"},
      {"count missing", "YatesiumBeacon 1\nstate=1\nversion=1\n"},
      {"version missing", "YatesiumBeacon 1\nstate=1\nfailed_count=0\n"},
      {"state twice",
       "YatesiumBeacon 1\nstate=1\nstate=1\nfailed_count=0\nversion=1\n"},
      {"an unknown line",
       "YatesiumBeacon 1\nstate=1\nfailed_count=0\nversion=1\nextra=1\n"},
      {"an empty line",
       "YatesiumBeacon 1\nstate=1\n\nfailed_count=0\nversion=1\n"},
      {"key in capitals", "YatesiumBeacon 1\nState=1\nfailed_count=0\nversion=1\n"},
      {"the registry's names",
       "YatesiumBeacon 1\nstate=1\nfailed_count=0\nVersion=1\n"},
  };
  // The checksum is FNV-1a over the body. It is worked out here on its own,
  // not with the code under test.
  for (const Case& c : cases) {
    g_test = c.name;
    const std::string body = c.body;
    uint32_t hash = 2166136261u;
    for (const char ch : body) {
      hash ^= static_cast<uint8_t>(ch);
      hash *= 16777619u;
    }
    char check[32];
    snprintf(check, sizeof(check), "check=%08x\n", hash);
    CHECK_FALSE(Parses(body + check));
  }

  g_test = "ParseRefusesWrongShapes";
  // The same hand-made checksum on a correct body is accepted, which shows
  // that the cases above were refused for their content.
  {
    const std::string body =
        "YatesiumBeacon 1\nstate=3\nfailed_count=7\nversion=1.2\n";
    uint32_t hash = 2166136261u;
    for (const char ch : body) {
      hash ^= static_cast<uint8_t>(ch);
      hash *= 16777619u;
    }
    char check[32];
    snprintf(check, sizeof(check), "check=%08x\n", hash);
    BeaconRecord record;
    CHECK_TRUE(yatesium::ParseBeacon(body + check, &record));
    CHECK_EQ(record.state, kBeaconSetupFailed);
    CHECK_EQ(record.failed_count, 7u);
    CHECK_EQ(record.version, std::string("1.2"));

    // The checksum in capitals, too short, too long, or wrong.
    snprintf(check, sizeof(check), "check=%08X\n", hash);
    if (std::string(check) != std::string("check=") + "00000000\n") {
      std::string upper = body + check;
      bool has_letter = false;
      for (const char ch : std::string(check).substr(6)) {
        has_letter = has_letter || (ch >= 'A' && ch <= 'F');
      }
      if (has_letter) {
        CHECK_FALSE(Parses(upper));
      }
    }
    snprintf(check, sizeof(check), "check=%07x\n", hash >> 4);
    CHECK_FALSE(Parses(body + check));
    snprintf(check, sizeof(check), "check=0%08x\n", hash);
    CHECK_FALSE(Parses(body + check));
    snprintf(check, sizeof(check), "check=%08x\n", hash + 1);
    CHECK_FALSE(Parses(body + check));
    CHECK_FALSE(Parses(body + "check=\n"));
    CHECK_FALSE(Parses(body));
  }
}

void TestParseLeavesRecordAloneOnFailure() {
  g_test = "ParseLeavesRecordAloneOnFailure";
  BeaconRecord record;
  record.state = kBeaconSetupFailed;
  record.failed_count = 5;
  record.version = "keep";
  CHECK_FALSE(yatesium::ParseBeacon("rubbish\n", &record));
  CHECK_EQ(record.state, kBeaconSetupFailed);
  CHECK_EQ(record.failed_count, 5u);
  CHECK_EQ(record.version, std::string("keep"));
}

// --- The start of the browser process: LeaveSetupBeacon -------------------

void TestLeaveWithNoBeacon() {
  g_test = "LeaveWithNoBeacon";
  FakeStorage storage;
  CHECK_FALSE(yatesium::LeaveSetupBeacon(&storage));
  CHECK_EQ(storage.writes, 0);
  CHECK_TRUE(storage.content.empty());
  CHECK_TRUE(storage.UsedCorrectly());
  CHECK_EQ(storage.ends, 1);
}

void TestLeaveWhenBeaconCannotBeOpened() {
  g_test = "LeaveWhenBeaconCannotBeOpened";
  FakeStorage storage;
  storage.Set(kBeaconEnabled, 0, kVersion);
  const std::string before = storage.content;
  storage.begin_fails = true;
  CHECK_FALSE(yatesium::LeaveSetupBeacon(&storage));
  CHECK_EQ(storage.reads, 0);
  CHECK_EQ(storage.writes, 0);
  CHECK_EQ(storage.ends, 0);
  CHECK_EQ(storage.content, before);
  CHECK_TRUE(storage.UsedCorrectly());
}

void TestLeaveWhenBeaconCannotBeRead() {
  g_test = "LeaveWhenBeaconCannotBeRead";
  FakeStorage storage;
  storage.Set(kBeaconEnabled, 0, kVersion);
  const std::string before = storage.content;
  storage.read_fails = true;
  CHECK_FALSE(yatesium::LeaveSetupBeacon(&storage));
  CHECK_EQ(storage.writes, 0);
  CHECK_EQ(storage.content, before);
  CHECK_TRUE(storage.UsedCorrectly());
}

void TestLeaveWithDamagedBeacon() {
  g_test = "LeaveWithDamagedBeacon";
  const std::string good = ValidFile();
  const std::string damaged[] = {
      "rubbish",
      std::string(300, 'x'),
      good.substr(0, good.size() - 1),
      good.substr(0, good.size() / 2),
      good + "x",
      std::string(good.size(), '\0'),
  };
  for (const std::string& content : damaged) {
    FakeStorage storage;
    storage.content = content;
    CHECK_FALSE(yatesium::LeaveSetupBeacon(&storage));
    // A damaged beacon is left for the browser to replace.
    CHECK_EQ(storage.writes, 0);
    CHECK_EQ(storage.content, content);
    CHECK_TRUE(storage.UsedCorrectly());
  }
}

void TestLeaveWhenDisabled() {
  g_test = "LeaveWhenDisabled";
  FakeStorage storage;
  storage.Set(kBeaconDisabled, 2, kVersion);
  const std::string before = storage.content;
  for (int i = 0; i < 5; ++i) {
    CHECK_FALSE(yatesium::LeaveSetupBeacon(&storage));
  }
  CHECK_EQ(storage.writes, 0);
  CHECK_EQ(storage.content, before);
  CHECK_TRUE(storage.UsedCorrectly());
}

void TestLeaveWhenEnabled() {
  g_test = "LeaveWhenEnabled";
  FakeStorage storage;
  // An old count is cleared: the last start went well.
  storage.Set(kBeaconEnabled, 1, kVersion);
  CHECK_TRUE(yatesium::LeaveSetupBeacon(&storage));
  BeaconRecord record;
  CHECK_TRUE(storage.Get(&record));
  CHECK_EQ(record.state, kBeaconSetupRunning);
  CHECK_EQ(record.failed_count, 0u);
  CHECK_EQ(record.version, std::string(kVersion));
  CHECK_EQ(storage.writes, 1);
  CHECK_TRUE(storage.UsedCorrectly());
}

void TestLeaveWhenEnabledButWriteFails() {
  g_test = "LeaveWhenEnabledButWriteFails";
  // The mark cannot be left, so the blocker must not run: a start that broke
  // would look like a good one.
  FakeStorage storage;
  storage.Set(kBeaconEnabled, 0, kVersion);
  const std::string before = storage.content;
  storage.write_fails = true;
  for (int i = 0; i < 3; ++i) {
    CHECK_FALSE(yatesium::LeaveSetupBeacon(&storage));
    CHECK_EQ(storage.content, before);
  }
  CHECK_TRUE(storage.UsedCorrectly());
}

void TestLeaveWhenEnabledButWriteIsCutShort() {
  g_test = "LeaveWhenEnabledButWriteIsCutShort";
  // For every length the write could stop at.
  const size_t full = ValidFile().size();
  for (size_t stored = 0; stored < full; ++stored) {
    FakeStorage storage;
    storage.Set(kBeaconEnabled, 0, kVersion);
    storage.write_stores_only = static_cast<int>(stored);
    CHECK_FALSE(yatesium::LeaveSetupBeacon(&storage));
    // What is left is not a beacon, so later starts keep the blocker off
    // until the browser has written a fresh one.
    storage.write_stores_only = -1;
    CHECK_FALSE(Parses(storage.content));
    CHECK_FALSE(yatesium::LeaveSetupBeacon(&storage));
    CHECK_FALSE(yatesium::ResetBeacon(&storage));
    const yatesium::BrowserBeaconResult result =
        yatesium::UpdateBeaconFromBrowser(&storage, kVersion);
    CHECK_TRUE(result.opened);
    CHECK_FALSE(result.had_record);
    CHECK_TRUE(result.enabled_for_version);
    CHECK_EQ(storage.State(), static_cast<uint32_t>(kBeaconEnabled));
    CHECK_TRUE(yatesium::LeaveSetupBeacon(&storage));
    CHECK_TRUE(storage.UsedCorrectly());
  }
}

void TestLeaveWhenWriteIsCutShortUnnoticed() {
  g_test = "LeaveWhenWriteIsCutShortUnnoticed";
  // The worst write: cut short, but reported as done. This start cannot know
  // and runs the blocker. If it then dies, the next start must not run it.
  const size_t full = ValidFile().size();
  for (size_t stored = 0; stored < full; ++stored) {
    FakeStorage storage;
    storage.Set(kBeaconEnabled, 0, kVersion);
    storage.write_stores_only = static_cast<int>(stored);
    storage.short_write_reports_success = true;
    CHECK_TRUE(yatesium::LeaveSetupBeacon(&storage));
    storage.write_stores_only = -1;
    // The start dies here. Next start:
    CHECK_FALSE(yatesium::LeaveSetupBeacon(&storage));
    CHECK_TRUE(storage.UsedCorrectly());
  }
}

void TestLeaveAfterStartsThatDidNotGetThrough() {
  g_test = "LeaveAfterStartsThatDidNotGetThrough";
  FakeStorage storage;
  storage.Set(kBeaconEnabled, 0, kVersion);
  // A start that runs the blocker and dies before the main function.
  CHECK_TRUE(yatesium::LeaveSetupBeacon(&storage));
  CHECK_EQ(storage.State(), static_cast<uint32_t>(kBeaconSetupRunning));

  // The next start sees the mark. The blocker stays off.
  CHECK_FALSE(yatesium::LeaveSetupBeacon(&storage));
  CHECK_EQ(storage.State(), static_cast<uint32_t>(kBeaconSetupRunning));
  CHECK_EQ(storage.FailedCount(), 1u);

  // That start dies as well (for another reason). The next one gives up.
  CHECK_FALSE(yatesium::LeaveSetupBeacon(&storage));
  CHECK_EQ(storage.State(), static_cast<uint32_t>(kBeaconSetupFailed));
  CHECK_EQ(storage.FailedCount(), 2u);

  // It stays given up, however often the browser is started.
  for (uint32_t i = 3; i < 10; ++i) {
    CHECK_FALSE(yatesium::LeaveSetupBeacon(&storage));
    CHECK_EQ(storage.State(), static_cast<uint32_t>(kBeaconSetupFailed));
    CHECK_EQ(storage.FailedCount(), i);
  }
  // A start that gets through does not turn "failed" back into "enabled".
  CHECK_TRUE(yatesium::ResetBeacon(&storage));
  CHECK_EQ(storage.State(), static_cast<uint32_t>(kBeaconSetupFailed));
  CHECK_TRUE(storage.UsedCorrectly());
}

void TestLeaveWhenRunningAndWriteFails() {
  g_test = "LeaveWhenRunningAndWriteFails";
  FakeStorage storage;
  storage.Set(kBeaconSetupRunning, 0, kVersion);
  const std::string before = storage.content;
  storage.write_fails = true;
  for (int i = 0; i < 5; ++i) {
    // The count cannot be kept, but the blocker stays off all the same.
    CHECK_FALSE(yatesium::LeaveSetupBeacon(&storage));
    CHECK_EQ(storage.content, before);
  }
  CHECK_TRUE(storage.UsedCorrectly());
}

void TestLeaveCountDoesNotWrap() {
  g_test = "LeaveCountDoesNotWrap";
  FakeStorage storage;
  const uint32_t max = std::numeric_limits<uint32_t>::max();
  storage.Set(kBeaconSetupRunning, max - 1, kVersion);
  CHECK_FALSE(yatesium::LeaveSetupBeacon(&storage));
  CHECK_EQ(storage.FailedCount(), max);
  CHECK_EQ(storage.State(), static_cast<uint32_t>(kBeaconSetupFailed));
  CHECK_FALSE(yatesium::LeaveSetupBeacon(&storage));
  // Wrapping to 0 would bring the count back under the limit.
  CHECK_EQ(storage.FailedCount(), max);
  CHECK_EQ(storage.State(), static_cast<uint32_t>(kBeaconSetupFailed));
  CHECK_TRUE(storage.UsedCorrectly());
}

// --- The main function was reached: ResetBeacon ---------------------------

void TestReset() {
  g_test = "Reset";
  {
    FakeStorage storage;
    storage.Set(kBeaconSetupRunning, 0, kVersion);
    CHECK_TRUE(yatesium::ResetBeacon(&storage));
    CHECK_EQ(storage.State(), static_cast<uint32_t>(kBeaconEnabled));
    CHECK_EQ(storage.writes, 1);
    CHECK_TRUE(storage.UsedCorrectly());
  }
  // The count of earlier bad starts is kept until a start with the blocker
  // goes well.
  {
    FakeStorage storage;
    storage.Set(kBeaconSetupRunning, 1, kVersion);
    CHECK_TRUE(yatesium::ResetBeacon(&storage));
    CHECK_EQ(storage.State(), static_cast<uint32_t>(kBeaconEnabled));
    CHECK_EQ(storage.FailedCount(), 1u);
  }
  // Other states are left exactly as they are, without a write.
  const uint32_t untouched[] = {kBeaconDisabled, kBeaconEnabled,
                                kBeaconSetupFailed};
  for (const uint32_t state : untouched) {
    FakeStorage storage;
    storage.Set(state, 3, kVersion);
    const std::string before = storage.content;
    CHECK_TRUE(yatesium::ResetBeacon(&storage));
    CHECK_EQ(storage.content, before);
    CHECK_EQ(storage.writes, 0);
    CHECK_TRUE(storage.UsedCorrectly());
  }
}

void TestResetFailures() {
  g_test = "ResetFailures";
  {
    FakeStorage storage;  // No beacon.
    CHECK_FALSE(yatesium::ResetBeacon(&storage));
    CHECK_EQ(storage.writes, 0);
    CHECK_TRUE(storage.UsedCorrectly());
  }
  {
    FakeStorage storage;
    storage.content = "rubbish";
    CHECK_FALSE(yatesium::ResetBeacon(&storage));
    CHECK_EQ(storage.writes, 0);
    CHECK_EQ(storage.content, std::string("rubbish"));
    CHECK_TRUE(storage.UsedCorrectly());
  }
  {
    FakeStorage storage;
    storage.Set(kBeaconSetupRunning, 0, kVersion);
    storage.begin_fails = true;
    CHECK_FALSE(yatesium::ResetBeacon(&storage));
    CHECK_EQ(storage.reads, 0);
    CHECK_EQ(storage.ends, 0);
    CHECK_TRUE(storage.UsedCorrectly());
  }
  {
    FakeStorage storage;
    storage.Set(kBeaconSetupRunning, 0, kVersion);
    storage.read_fails = true;
    CHECK_FALSE(yatesium::ResetBeacon(&storage));
    CHECK_EQ(storage.writes, 0);
    CHECK_TRUE(storage.UsedCorrectly());
  }
  {
    // The reset cannot be written. The mark stays, so the next start counts
    // this one as bad and keeps the blocker off: the safe direction.
    FakeStorage storage;
    storage.Set(kBeaconSetupRunning, 0, kVersion);
    storage.write_fails = true;
    CHECK_FALSE(yatesium::ResetBeacon(&storage));
    CHECK_EQ(storage.State(), static_cast<uint32_t>(kBeaconSetupRunning));
    storage.write_fails = false;
    CHECK_FALSE(yatesium::LeaveSetupBeacon(&storage));
    CHECK_EQ(storage.FailedCount(), 1u);
    CHECK_TRUE(storage.UsedCorrectly());
  }
  {
    // The reset is cut short. What is left is not a beacon.
    FakeStorage storage;
    storage.Set(kBeaconSetupRunning, 0, kVersion);
    storage.write_stores_only = 20;
    CHECK_FALSE(yatesium::ResetBeacon(&storage));
    storage.write_stores_only = -1;
    CHECK_FALSE(yatesium::LeaveSetupBeacon(&storage));
    CHECK_TRUE(storage.UsedCorrectly());
  }
}

// --- The running browser: UpdateBeaconFromBrowser -------------------------

void TestBrowserCreatesBeacon() {
  g_test = "BrowserCreatesBeacon";
  FakeStorage storage;
  const yatesium::BrowserBeaconResult result =
      yatesium::UpdateBeaconFromBrowser(&storage, kVersion);
  CHECK_TRUE(result.opened);
  CHECK_FALSE(result.had_record);
  CHECK_TRUE(result.enabled_for_version);
  CHECK_FALSE(result.write_failed);
  BeaconRecord record;
  CHECK_TRUE(storage.Get(&record));
  CHECK_EQ(record.state, kBeaconEnabled);
  CHECK_EQ(record.failed_count, 0u);
  CHECK_EQ(record.version, std::string(kVersion));
  CHECK_TRUE(storage.UsedCorrectly());
}

void TestBrowserReplacesDamagedBeacon() {
  g_test = "BrowserReplacesDamagedBeacon";
  const std::string good = ValidFile();
  const std::string damaged[] = {"rubbish", std::string(300, 'x'),
                                 good.substr(0, 10), good + good};
  for (const std::string& content : damaged) {
    FakeStorage storage;
    storage.content = content;
    const yatesium::BrowserBeaconResult result =
        yatesium::UpdateBeaconFromBrowser(&storage, kVersion);
    CHECK_FALSE(result.had_record);
    CHECK_TRUE(result.enabled_for_version);
    CHECK_EQ(storage.State(), static_cast<uint32_t>(kBeaconEnabled));
    CHECK_TRUE(storage.UsedCorrectly());
  }
}

void TestBrowserSameVersion() {
  g_test = "BrowserSameVersion";
  // Enabled, running and disabled are left alone, without a write.
  const uint32_t untouched[] = {kBeaconDisabled, kBeaconEnabled,
                                kBeaconSetupRunning};
  for (const uint32_t state : untouched) {
    FakeStorage storage;
    storage.Set(state, 1, kVersion);
    const std::string before = storage.content;
    const yatesium::BrowserBeaconResult result =
        yatesium::UpdateBeaconFromBrowser(&storage, kVersion);
    CHECK_TRUE(result.opened);
    CHECK_TRUE(result.had_record);
    CHECK_EQ(result.found_state, state);
    CHECK_EQ(result.found_failed_count, 1u);
    CHECK_FALSE(result.enabled_for_version);
    CHECK_FALSE(result.write_failed);
    CHECK_EQ(storage.writes, 0);
    CHECK_EQ(storage.content, before);
    CHECK_TRUE(storage.UsedCorrectly());
  }
  // Failed becomes disabled, and the blocker is then off for this version.
  FakeStorage storage;
  storage.Set(kBeaconSetupFailed, 2, kVersion);
  const yatesium::BrowserBeaconResult result =
      yatesium::UpdateBeaconFromBrowser(&storage, kVersion);
  CHECK_EQ(result.found_state, static_cast<uint32_t>(kBeaconSetupFailed));
  CHECK_FALSE(result.enabled_for_version);
  CHECK_EQ(storage.State(), static_cast<uint32_t>(kBeaconDisabled));
  for (int i = 0; i < 3; ++i) {
    CHECK_FALSE(yatesium::LeaveSetupBeacon(&storage));
    yatesium::UpdateBeaconFromBrowser(&storage, kVersion);
    CHECK_EQ(storage.State(), static_cast<uint32_t>(kBeaconDisabled));
  }
  CHECK_TRUE(storage.UsedCorrectly());
}

void TestBrowserNewVersion() {
  g_test = "BrowserNewVersion";
  // A new browser version gives the blocker a new chance, whatever happened.
  for (uint32_t state = 0; state < yatesium::kBeaconStateCount; ++state) {
    FakeStorage storage;
    storage.Set(state, 7, "158.0.8127.37");
    const yatesium::BrowserBeaconResult result =
        yatesium::UpdateBeaconFromBrowser(&storage, kVersion);
    CHECK_TRUE(result.had_record);
    CHECK_EQ(result.found_state, state);
    CHECK_TRUE(result.enabled_for_version);
    BeaconRecord record;
    CHECK_TRUE(storage.Get(&record));
    CHECK_EQ(record.state, kBeaconEnabled);
    CHECK_EQ(record.failed_count, 0u);
    CHECK_EQ(record.version, std::string(kVersion));
    CHECK_TRUE(storage.UsedCorrectly());
  }
}

void TestBrowserFailures() {
  g_test = "BrowserFailures";
  {
    FakeStorage storage;
    storage.begin_fails = true;
    const yatesium::BrowserBeaconResult result =
        yatesium::UpdateBeaconFromBrowser(&storage, kVersion);
    CHECK_FALSE(result.opened);
    CHECK_FALSE(result.had_record);
    CHECK_FALSE(result.enabled_for_version);
    CHECK_EQ(storage.reads, 0);
    CHECK_EQ(storage.writes, 0);
    CHECK_EQ(storage.ends, 0);
    CHECK_TRUE(storage.UsedCorrectly());
  }
  {
    // Reading fails: treated as no beacon, and a fresh one is written.
    FakeStorage storage;
    storage.Set(kBeaconDisabled, 2, kVersion);
    storage.read_fails = true;
    const yatesium::BrowserBeaconResult result =
        yatesium::UpdateBeaconFromBrowser(&storage, kVersion);
    CHECK_TRUE(result.opened);
    CHECK_FALSE(result.had_record);
    CHECK_TRUE(storage.UsedCorrectly());
  }
  {
    FakeStorage storage;
    storage.write_fails = true;
    const yatesium::BrowserBeaconResult result =
        yatesium::UpdateBeaconFromBrowser(&storage, kVersion);
    CHECK_TRUE(result.opened);
    CHECK_TRUE(result.write_failed);
    CHECK_FALSE(result.enabled_for_version);
    CHECK_TRUE(storage.content.empty());
    // With no beacon written, the blocker stays off.
    storage.write_fails = false;
    CHECK_FALSE(yatesium::LeaveSetupBeacon(&storage));
    CHECK_TRUE(storage.UsedCorrectly());
  }
  {
    // "Failed" cannot be turned into "disabled". It stays failed, which keeps
    // the blocker off just the same.
    FakeStorage storage;
    storage.Set(kBeaconSetupFailed, 2, kVersion);
    storage.write_fails = true;
    const yatesium::BrowserBeaconResult result =
        yatesium::UpdateBeaconFromBrowser(&storage, kVersion);
    CHECK_TRUE(result.write_failed);
    storage.write_fails = false;
    CHECK_FALSE(yatesium::LeaveSetupBeacon(&storage));
    CHECK_TRUE(storage.UsedCorrectly());
  }
  {
    // A version the file cannot hold. Nothing is written, so the blocker
    // stays off. Better than a file that cannot be read back.
    const std::string bad_versions[] = {"159 beta", "159\n", std::string(65, '1')};
    for (const std::string& version : bad_versions) {
      FakeStorage storage;
      const yatesium::BrowserBeaconResult result =
          yatesium::UpdateBeaconFromBrowser(&storage, version);
      CHECK_TRUE(result.write_failed);
      CHECK_FALSE(result.enabled_for_version);
      CHECK_EQ(storage.writes, 0);
      CHECK_TRUE(storage.content.empty());
      CHECK_FALSE(yatesium::LeaveSetupBeacon(&storage));
      CHECK_TRUE(storage.UsedCorrectly());
    }
  }
}

// --- The move from the registry: ImportOldBeacon --------------------------

yatesium::OldBeaconValues Old(uint32_t state,
                              uint32_t failed_count,
                              const std::string& version) {
  yatesium::OldBeaconValues old_values;
  old_values.has_state = true;
  old_values.state = state;
  old_values.has_failed_count = true;
  old_values.failed_count = failed_count;
  old_values.version = version;
  return old_values;
}

void TestImport() {
  g_test = "Import";
  for (uint32_t state = 0; state < yatesium::kBeaconStateCount; ++state) {
    FakeStorage storage;
    CHECK_TRUE(yatesium::ImportOldBeacon(&storage, Old(state, 2, kVersion)));
    BeaconRecord record;
    CHECK_TRUE(storage.Get(&record));
    CHECK_EQ(record.state, state);
    CHECK_EQ(record.failed_count, 2u);
    CHECK_EQ(record.version, std::string(kVersion));
    CHECK_TRUE(storage.UsedCorrectly());
  }
  // The point of the move: a blocker that was disabled stays disabled for
  // the same browser version.
  {
    FakeStorage storage;
    CHECK_TRUE(
        yatesium::ImportOldBeacon(&storage, Old(kBeaconDisabled, 2, kVersion)));
    const yatesium::BrowserBeaconResult result =
        yatesium::UpdateBeaconFromBrowser(&storage, kVersion);
    CHECK_FALSE(result.enabled_for_version);
    CHECK_EQ(storage.State(), static_cast<uint32_t>(kBeaconDisabled));
    CHECK_FALSE(yatesium::LeaveSetupBeacon(&storage));
  }
  // A count that was never written counts as 0.
  {
    FakeStorage storage;
    yatesium::OldBeaconValues old_values = Old(kBeaconEnabled, 9, kVersion);
    old_values.has_failed_count = false;
    CHECK_TRUE(yatesium::ImportOldBeacon(&storage, old_values));
    CHECK_EQ(storage.FailedCount(), 0u);
  }
}

void TestImportDoesNotOverwrite() {
  g_test = "ImportDoesNotOverwrite";
  FakeStorage storage;
  storage.Set(kBeaconDisabled, 2, kVersion);
  const std::string before = storage.content;
  CHECK_FALSE(
      yatesium::ImportOldBeacon(&storage, Old(kBeaconEnabled, 0, kVersion)));
  CHECK_EQ(storage.content, before);
  CHECK_EQ(storage.writes, 0);
  CHECK_TRUE(storage.UsedCorrectly());
}

void TestImportFailures() {
  g_test = "ImportFailures";
  {
    // No state in the registry: nothing to move.
    FakeStorage storage;
    yatesium::OldBeaconValues old_values = Old(kBeaconEnabled, 0, kVersion);
    old_values.has_state = false;
    CHECK_FALSE(yatesium::ImportOldBeacon(&storage, old_values));
    CHECK_TRUE(storage.content.empty());
    CHECK_TRUE(storage.UsedCorrectly());
  }
  {
    // A state that is not a state.
    const uint32_t bad_states[] = {4, 5, 255, 4294967295u};
    for (const uint32_t state : bad_states) {
      FakeStorage storage;
      CHECK_FALSE(yatesium::ImportOldBeacon(&storage, Old(state, 0, kVersion)));
      CHECK_TRUE(storage.content.empty());
      CHECK_TRUE(storage.UsedCorrectly());
    }
  }
  {
    // A version the file cannot hold is dropped, the state is kept. The
    // browser then sees another version and starts afresh.
    const std::string bad_versions[] = {"159 beta", "a\nstate=1",
                                        std::string(200, '1')};
    for (const std::string& version : bad_versions) {
      FakeStorage storage;
      CHECK_TRUE(
          yatesium::ImportOldBeacon(&storage, Old(kBeaconEnabled, 0, version)));
      BeaconRecord record;
      CHECK_TRUE(storage.Get(&record));
      CHECK_EQ(record.state, kBeaconEnabled);
      CHECK_TRUE(record.version.empty());
      CHECK_TRUE(storage.UsedCorrectly());
    }
  }
  {
    FakeStorage storage;
    storage.begin_fails = true;
    CHECK_FALSE(
        yatesium::ImportOldBeacon(&storage, Old(kBeaconEnabled, 0, kVersion)));
    CHECK_EQ(storage.ends, 0);
    CHECK_TRUE(storage.UsedCorrectly());
  }
  {
    FakeStorage storage;
    storage.write_fails = true;
    CHECK_FALSE(
        yatesium::ImportOldBeacon(&storage, Old(kBeaconEnabled, 0, kVersion)));
    CHECK_TRUE(storage.content.empty());
    CHECK_TRUE(storage.UsedCorrectly());
  }
  {
    // A damaged file counts as no beacon and is replaced.
    FakeStorage storage;
    storage.content = "rubbish";
    CHECK_TRUE(
        yatesium::ImportOldBeacon(&storage, Old(kBeaconDisabled, 2, kVersion)));
    CHECK_EQ(storage.State(), static_cast<uint32_t>(kBeaconDisabled));
    CHECK_TRUE(storage.UsedCorrectly());
  }
}

// --- Whole runs ------------------------------------------------------------

// One start of the browser. `dies_in_blocker`: the process dies while the
// blocker is being switched on, before the main function. Returns true if the
// blocker ran.
bool Start(FakeStorage* storage, bool dies_in_blocker) {
  const bool blocker_runs = yatesium::LeaveSetupBeacon(storage);
  if (blocker_runs && dies_in_blocker) {
    return true;
  }
  yatesium::ResetBeacon(storage);
  yatesium::UpdateBeaconFromBrowser(storage, kVersion);
  return true == blocker_runs;
}

void TestFirstRunAndNormalRuns() {
  g_test = "FirstRunAndNormalRuns";
  FakeStorage storage;
  // The very first start has no beacon: blocker off, and the browser writes
  // one. From the second start on the blocker runs.
  CHECK_FALSE(Start(&storage, false));
  for (int i = 0; i < 20; ++i) {
    CHECK_TRUE(Start(&storage, false));
    CHECK_EQ(storage.State(), static_cast<uint32_t>(kBeaconEnabled));
    CHECK_EQ(storage.FailedCount(), 0u);
  }
  CHECK_TRUE(storage.UsedCorrectly());
}

void TestBlockerThatAlwaysBreaksStartup() {
  g_test = "BlockerThatAlwaysBreaksStartup";
  // The case the beacon exists for. The blocker kills every start it runs in.
  // The browser must come up on the start after each bad one, so the user is
  // never locked out.
  FakeStorage storage;
  storage.Set(kBeaconEnabled, 0, kVersion);
  bool last_start_was_bad = false;
  int good_starts = 0;
  for (int i = 0; i < 50; ++i) {
    const bool blocker_ran = yatesium::LeaveSetupBeacon(&storage);
    if (blocker_ran) {
      // Never two bad starts in a row.
      CHECK_FALSE(last_start_was_bad);
      last_start_was_bad = true;
      continue;  // The process died.
    }
    last_start_was_bad = false;
    ++good_starts;
    yatesium::ResetBeacon(&storage);
    yatesium::UpdateBeaconFromBrowser(&storage, kVersion);
  }
  CHECK_TRUE(good_starts >= 25);
  CHECK_TRUE(storage.UsedCorrectly());
}

void TestTwoBadStartsDisableUntilNewVersion() {
  g_test = "TwoBadStartsDisableUntilNewVersion";
  FakeStorage storage;
  storage.Set(kBeaconEnabled, 0, kVersion);
  // The blocker runs and the start dies.
  CHECK_TRUE(yatesium::LeaveSetupBeacon(&storage));
  // The next two starts die before the main function too, for any reason.
  CHECK_FALSE(yatesium::LeaveSetupBeacon(&storage));
  CHECK_FALSE(yatesium::LeaveSetupBeacon(&storage));
  CHECK_EQ(storage.State(), static_cast<uint32_t>(kBeaconSetupFailed));
  // The browser comes up and disables the blocker for this version.
  CHECK_FALSE(Start(&storage, false));
  CHECK_EQ(storage.State(), static_cast<uint32_t>(kBeaconDisabled));
  for (int i = 0; i < 10; ++i) {
    CHECK_FALSE(Start(&storage, false));
  }
  // A new browser version enables it again from the start after.
  CHECK_FALSE(yatesium::LeaveSetupBeacon(&storage));
  yatesium::ResetBeacon(&storage);
  yatesium::UpdateBeaconFromBrowser(&storage, "160.0.1.2");
  CHECK_EQ(storage.State(), static_cast<uint32_t>(kBeaconEnabled));
  CHECK_TRUE(yatesium::LeaveSetupBeacon(&storage));
  CHECK_TRUE(storage.UsedCorrectly());
}

void TestSecondProcessDuringStart() {
  g_test = "SecondProcessDuringStart";
  // The browser is started twice at almost the same moment. The second
  // process sees the mark of the first.
  FakeStorage storage;
  storage.Set(kBeaconEnabled, 0, kVersion);
  CHECK_TRUE(yatesium::LeaveSetupBeacon(&storage));   // First process.
  CHECK_FALSE(yatesium::LeaveSetupBeacon(&storage));  // Second process.
  CHECK_TRUE(yatesium::ResetBeacon(&storage));        // First reaches main.
  CHECK_TRUE(yatesium::ResetBeacon(&storage));        // Second reaches main.
  CHECK_EQ(storage.State(), static_cast<uint32_t>(kBeaconEnabled));
  // Nothing was lost: the next start runs the blocker again.
  CHECK_TRUE(Start(&storage, false));
  CHECK_EQ(storage.FailedCount(), 0u);

  // The second process cannot open the beacon at all, because the first has
  // it open. It keeps the blocker off and changes nothing.
  storage.begin_fails = true;
  const std::string before = storage.content;
  CHECK_FALSE(yatesium::LeaveSetupBeacon(&storage));
  CHECK_FALSE(yatesium::ResetBeacon(&storage));
  CHECK_EQ(storage.content, before);
  storage.begin_fails = false;
  CHECK_TRUE(Start(&storage, false));
  CHECK_TRUE(storage.UsedCorrectly());
}

void TestFolderThatCannotBeWritten() {
  g_test = "FolderThatCannotBeWritten";
  // The program folder is read-only: the beacon can never be opened. The
  // browser must start every time, with the blocker off.
  FakeStorage storage;
  storage.begin_fails = true;
  for (int i = 0; i < 10; ++i) {
    CHECK_FALSE(Start(&storage, false));
  }
  // The beacon can be read but never written.
  FakeStorage read_only;
  read_only.Set(kBeaconEnabled, 0, kVersion);
  read_only.write_fails = true;
  for (int i = 0; i < 10; ++i) {
    CHECK_FALSE(Start(&read_only, false));
  }
  CHECK_TRUE(storage.UsedCorrectly());
  CHECK_TRUE(read_only.UsedCorrectly());
}

void TestBlockerNeverRunsWithoutTheMark() {
  g_test = "BlockerNeverRunsWithoutTheMark";
  // The rule behind everything else, tried against every state, every kind of
  // failure and several kinds of damage: if LeaveSetupBeacon() says the
  // blocker may run, the beacon then reads "setup running", unless the write
  // was cut short without being noticed, in which case it does not read at
  // all. It never still reads "enabled".
  const std::string good = ValidFile();
  for (uint32_t state = 0; state <= yatesium::kBeaconStateCount; ++state) {
    for (int failure = 0; failure < 6; ++failure) {
      for (int stored = -1; stored < static_cast<int>(good.size()); stored += 7) {
        FakeStorage storage;
        if (state < yatesium::kBeaconStateCount) {
          storage.Set(state, 1, kVersion);
        } else {
          storage.content = good.substr(0, good.size() - 3);
        }
        storage.begin_fails = failure == 1;
        storage.read_fails = failure == 2;
        storage.write_fails = failure == 3;
        if (failure >= 4) {
          storage.write_stores_only = stored < 0 ? 0 : stored;
          storage.short_write_reports_success = failure == 5;
        }
        const bool may_run = yatesium::LeaveSetupBeacon(&storage);
        if (may_run) {
          CHECK_EQ(state, static_cast<uint32_t>(kBeaconEnabled));
          BeaconRecord record;
          if (storage.Get(&record)) {
            CHECK_EQ(record.state, kBeaconSetupRunning);
          } else {
            CHECK_EQ(failure, 5);
          }
        }
        CHECK_TRUE(storage.UsedCorrectly());
      }
    }
  }
}

}  // namespace

int main() {
  TestRoundTrip();
  TestExactText();
  TestSerializeRefusesBadRecords();
  TestParseRefusesCutFiles();
  TestParseRefusesEveryChangedByte();
  TestParseRefusesOldContentLeftBehind();
  TestParseRefusesWrongShapes();
  TestParseLeavesRecordAloneOnFailure();

  TestLeaveWithNoBeacon();
  TestLeaveWhenBeaconCannotBeOpened();
  TestLeaveWhenBeaconCannotBeRead();
  TestLeaveWithDamagedBeacon();
  TestLeaveWhenDisabled();
  TestLeaveWhenEnabled();
  TestLeaveWhenEnabledButWriteFails();
  TestLeaveWhenEnabledButWriteIsCutShort();
  TestLeaveWhenWriteIsCutShortUnnoticed();
  TestLeaveAfterStartsThatDidNotGetThrough();
  TestLeaveWhenRunningAndWriteFails();
  TestLeaveCountDoesNotWrap();

  TestReset();
  TestResetFailures();

  TestBrowserCreatesBeacon();
  TestBrowserReplacesDamagedBeacon();
  TestBrowserSameVersion();
  TestBrowserNewVersion();
  TestBrowserFailures();

  TestImport();
  TestImportDoesNotOverwrite();
  TestImportFailures();

  TestFirstRunAndNormalRuns();
  TestBlockerThatAlwaysBreaksStartup();
  TestTwoBadStartsDisableUntilNewVersion();
  TestSecondProcessDuringStart();
  TestFolderThatCannotBeWritten();
  TestBlockerNeverRunsWithoutTheMark();

  if (g_failures != 0) {
    printf("%d of %d checks FAILED\n", g_failures, g_checks);
    return 1;
  }
  printf("beacon tests: all %d checks passed\n", g_checks);
  return 0;
}
