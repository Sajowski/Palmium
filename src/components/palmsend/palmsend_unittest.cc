// Copyright 2026 The Palmium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/process/process_handle.h"
#include "base/process/process_metrics.h"
#include "base/rand_util.h"
#include "base/test/run_until.h"
#include "base/test/task_environment.h"
#include "base/test/test_future.h"
#include "build/build_config.h"
#include "components/palmsend/crypto.h"
#include "components/palmsend/engine.h"
#include "components/palmsend/file_sink.h"
#include "testing/gtest/include/gtest/gtest.h"

namespace palmsend {
namespace {

// Tests running in parallel must not hear each other.
uint16_t TestUdpPort() {
  return 20000 + base::GetCurrentProcId() % 10000;
}

// A device with everything its engine reported.
struct Device {
  explicit Device(char id_char, const std::string& name) {
    local.id = std::string(32, id_char);
    local.name = name;
    local.kind = "linux";
    Engine::Callbacks callbacks;
    callbacks.on_nearby = base::BindRepeating(
        [](Device* d, const std::vector<NearbyDevice>& n) { d->nearby = n; },
        this);
    callbacks.on_pairing_offer = base::BindRepeating(
        [](Device* d, const std::optional<PairingOffer>& o) {
          d->offer = o;
          ++d->offers;
        },
        this);
    callbacks.on_paired = base::BindRepeating(
        [](Device* d, const Peer& p) { d->peers.push_back(p); }, this);
    callbacks.on_peer_seen = base::DoNothing();
    callbacks.on_unpaired = base::BindRepeating(
        [](Device* d, const std::string& id) { d->unpaired = id; }, this);
    callbacks.on_transfer = base::BindRepeating(
        [](Device* d, const Transfer& t) {
          d->transfer = t;
          if (d->on_progress && t.done_bytes > 0) {
            std::move(d->on_progress).Run();
          }
        },
        this);
    callbacks.on_incoming_files = base::BindRepeating(
        [](Device* d, const Transfer& t) { d->incoming = t; }, this);
    callbacks.on_link = base::BindRepeating(
        [](Device* d, const std::string&, const std::string& url,
           const std::string& title) { d->link = url + " " + title; },
        this);
    callbacks.on_text = base::BindRepeating(
        [](Device* d, const std::string&, const std::string& text, bool live) {
          d->text = text;
        },
        this);
    callbacks.on_tabs_request = base::BindRepeating(
        [](Device* d, const std::string&,
           base::OnceCallback<void(std::optional<std::vector<OpenTab>>)>
               callback) {
          ++d->tabs_requests;
          std::move(callback).Run(d->tabs);
        },
        this);
    engine = std::make_unique<Engine>(
        std::move(callbacks), base::BindRepeating(&CreateDiskFileSink),
        Engine::Options{.tcp_port = 0, .udp_port = TestUdpPort()});
    engine->Start(local);
  }

  net::IPEndPoint endpoint() const {
    return net::IPEndPoint(net::IPAddress::IPv4Localhost(),
                           engine->tcp_port());
  }

  LocalDevice local;
  std::vector<NearbyDevice> nearby;
  std::optional<PairingOffer> offer;
  int offers = 0;
  std::vector<Peer> peers;
  std::string unpaired;
  std::optional<Transfer> transfer;
  std::optional<Transfer> incoming;
  std::string link;
  std::string text;
  std::optional<std::vector<OpenTab>> tabs;
  int tabs_requests = 0;
  base::OnceClosure on_progress;
  std::unique_ptr<Engine> engine;
};

class PalmSendTest : public testing::Test {
 protected:
  void SetUp() override {
    ASSERT_TRUE(dir_.CreateUniqueTempDir());
    in_ = dir_.GetPath().AppendASCII("in");
    out_ = dir_.GetPath().AppendASCII("out");
    ASSERT_TRUE(base::CreateDirectory(out_));
  }

  PairError Pair(Device& from,
                 Device& to,
                 const std::string& code,
                 bool is_token = false) {
    base::test::TestFuture<PairError> result;
    from.engine->Pair(to.local.id, {to.endpoint()}, code, is_token,
                      result.GetCallback());
    return result.Get();
  }

  void PairDevices() {
    b_.engine->StartPairing();
    ASSERT_TRUE(b_.offer);
    ASSERT_EQ(PairError::kNone, Pair(a_, b_, b_.offer->pin));
    ASSERT_EQ(1u, a_.peers.size());
    ASSERT_EQ(1u, b_.peers.size());
  }

  SendStatus SendLink(Device& from, Device& to) {
    base::test::TestFuture<SendStatus> result;
    from.engine->SendLink(to.local.id, "https://example.com/", "Example",
                          result.GetCallback());
    return result.Get();
  }

  SendStatus SendText(Device& from, Device& to, const std::string& text,
                      bool live) {
    base::test::TestFuture<SendStatus> result;
    from.engine->SendText(to.local.id, text, live, result.GetCallback());
    return result.Get();
  }

  OutgoingFile MakeFile(const std::string& name, const std::string& contents) {
    OutgoingFile file;
    file.path = out_.AppendASCII(name);
    file.name = name;
    EXPECT_TRUE(base::WriteFile(file.path, contents));
    return file;
  }

  bool WaitForIncoming(Device& device) {
    return base::test::RunUntil([&] { return device.incoming.has_value(); });
  }

  bool WaitForFinish(Device& device) {
    return base::test::RunUntil(
        [&] { return device.transfer && device.transfer->finished(); });
  }

  base::test::TaskEnvironment env_{
      base::test::TaskEnvironment::MainThreadType::IO};
  base::ScopedTempDir dir_;
  base::FilePath in_;
  base::FilePath out_;
  Device a_{'a', "Laptop"};
  Device b_{'b', "Telefon"};
};

TEST_F(PalmSendTest, DevicesDiscoverEachOther) {
  if (Discovery::GetInterfaces().empty()) {
    GTEST_SKIP() << "No network";
  }
  EXPECT_TRUE(base::test::RunUntil(
      [&] { return a_.nearby.size() == 1 && b_.nearby.size() == 1; }));
  EXPECT_EQ("Telefon", a_.nearby[0].name);
  EXPECT_EQ("Laptop", b_.nearby[0].name);
  EXPECT_EQ(b_.engine->tcp_port(), a_.nearby[0].endpoint.port());
  // Leaving is noticed at once.
  b_.engine->Stop();
  EXPECT_TRUE(base::test::RunUntil([&] { return a_.nearby.empty(); }));
}

TEST_F(PalmSendTest, PairWithPin) {
  PairDevices();
  EXPECT_EQ(a_.peers[0].key, b_.peers[0].key);
  EXPECT_EQ("Telefon", a_.peers[0].name);
  EXPECT_EQ("Laptop", b_.peers[0].name);
  // A code works once.
  EXPECT_FALSE(b_.offer);
  EXPECT_EQ(PairError::kNotPairing, Pair(a_, b_, "123456"));
}

TEST_F(PalmSendTest, PairWithToken) {
  b_.engine->StartPairing();
  const std::string token = b_.offer->token;
  EXPECT_EQ(PairError::kWrongCode, Pair(a_, b_, token));  // Not a PIN.
  EXPECT_EQ(PairError::kNone, Pair(a_, b_, token, /*is_token=*/true));
  EXPECT_EQ(SendStatus::kOk, SendLink(a_, b_));
}

TEST_F(PalmSendTest, WrongPinsReplaceThenEndTheOffer) {
  b_.engine->StartPairing();
  const std::string first = b_.offer->pin;
  for (int i = 0; i < 14; ++i) {
    EXPECT_EQ(PairError::kWrongCode, Pair(a_, b_, "x"));
    EXPECT_EQ(1 + (i + 1) / 5, b_.offers);
  }
  EXPECT_EQ(PairError::kTooManyTries, Pair(a_, b_, "x"));
  EXPECT_FALSE(b_.offer);
  EXPECT_TRUE(a_.peers.empty());
  EXPECT_TRUE(b_.peers.empty());
}

TEST_F(PalmSendTest, LinksAndTextBothWays) {
  PairDevices();
  EXPECT_EQ(SendStatus::kOk, SendLink(a_, b_));
  EXPECT_EQ("https://example.com/ Example", b_.link);
  EXPECT_EQ(SendStatus::kOk, SendLink(b_, a_));
  EXPECT_EQ("https://example.com/ Example", a_.link);
  const std::string text = "Zażółć gęślą jaźń \U0001F334\n\"\x01";
  EXPECT_EQ(SendStatus::kOk, SendText(a_, b_, text, false));
  EXPECT_EQ(text, b_.text);
  const std::string big(kMaxTextBytes, '\x02');
  EXPECT_EQ(SendStatus::kOk, SendText(a_, b_, big, false));
  EXPECT_EQ(big, b_.text);
}

TEST_F(PalmSendTest, FalseAnnouncementsDontGetInTheWay) {
  PairDevices();
  // Another device claims to be b_.
  Device impostor('b', "Oszust");
  ASSERT_TRUE(base::test::RunUntil([&] {
    return !a_.nearby.empty() && a_.nearby[0].endpoint.port() ==
                                     impostor.engine->tcp_port();
  }));
  EXPECT_EQ(SendStatus::kOk, SendLink(a_, b_));
  EXPECT_EQ("https://example.com/ Example", b_.link);
  EXPECT_TRUE(impostor.link.empty());
}

TEST_F(PalmSendTest, LiveTextNeedsLiveClipboardOnTheReceiver) {
  PairDevices();
  EXPECT_EQ(SendStatus::kBlocked, SendText(a_, b_, "x", true));
  b_.engine->SetLiveClipboard(true);
  EXPECT_EQ(SendStatus::kOk, SendText(a_, b_, "x", true));
}

TEST_F(PalmSendTest, OpenTabs) {
  using Result = base::test::TestFuture<SendStatus, std::vector<OpenTab>>;
  PairDevices();
  {
    Result result;
    a_.engine->GetTabs(b_.local.id, result.GetCallback());
    EXPECT_EQ(SendStatus::kUnavailable, result.Get<0>());
  }
  b_.tabs.emplace();
  {
    Result result;
    a_.engine->GetTabs(b_.local.id, result.GetCallback());
    EXPECT_EQ(SendStatus::kOk, result.Get<0>());
    EXPECT_TRUE(result.Get<1>().empty());
  }
  b_.tabs->push_back({"https://example.com/ż", "Zażółć \"gęślą\"", false});
  b_.tabs->push_back({"https://example.com/2", "", true});
  // Too long to be of use.
  b_.tabs->push_back(
      {"https://example.com/" + std::string(kMaxTabUrlBytes, 'x'), "x", false});
  for (size_t i = 0; i < 2 * kMaxTabs; ++i) {
    b_.tabs->push_back({"https://example.com/", std::string(5000, 'x'), false});
  }
  {
    Result result;
    a_.engine->GetTabs(b_.local.id, result.GetCallback());
    EXPECT_EQ(SendStatus::kOk, result.Get<0>());
    const auto& tabs = result.Get<1>();
    ASSERT_EQ(kMaxTabs, tabs.size());
    EXPECT_EQ("https://example.com/ż", tabs[0].url);
    EXPECT_EQ("Zażółć \"gęślą\"", tabs[0].title);
    EXPECT_FALSE(tabs[0].incognito);
    EXPECT_TRUE(tabs[1].incognito);
    EXPECT_EQ(kMaxTabTitleBytes, tabs[2].title.size());
  }
  // Not even asked for when the rules forbid it.
  EXPECT_EQ(3, b_.tabs_requests);
  Peer peer = b_.peers[0];
  peer.allow_tabs = false;
  b_.engine->SetPeers({peer});
  Result result;
  a_.engine->GetTabs(b_.local.id, result.GetCallback());
  EXPECT_EQ(SendStatus::kBlocked, result.Get<0>());
  EXPECT_TRUE(result.Get<1>().empty());
  EXPECT_EQ(3, b_.tabs_requests);
}

TEST_F(PalmSendTest, RulesAreEnforced) {
  PairDevices();
  Peer peer = b_.peers[0];
  peer.allow_files = peer.allow_links = peer.allow_clipboard = false;
  b_.engine->SetPeers({peer});
  EXPECT_EQ(SendStatus::kBlocked, SendLink(a_, b_));
  EXPECT_EQ(SendStatus::kBlocked, SendText(a_, b_, "x", false));
  a_.engine->SendFiles(1, b_.local.id, {MakeFile("a.txt", "a")});
  ASSERT_TRUE(WaitForFinish(a_));
  EXPECT_EQ(TransferState::kRejected, a_.transfer->state);
  EXPECT_EQ("blocked", a_.transfer->error);
  EXPECT_TRUE(b_.link.empty());
  EXPECT_TRUE(b_.text.empty());
  EXPECT_FALSE(b_.incoming);
}

TEST_F(PalmSendTest, StrangersAreRefused) {
  PairDevices();
  // Same id, but a different key: an impostor.
  Peer forged = a_.peers[0];
  forged.key[0] ^= 1;
  a_.engine->SetPeers({forged});
  EXPECT_EQ(SendStatus::kUnpaired, SendLink(a_, b_));
  b_.engine->SetPeers({});
  a_.engine->SetPeers({a_.peers[0]});
  EXPECT_EQ(SendStatus::kUnpaired, SendLink(a_, b_));
  EXPECT_TRUE(b_.link.empty());
}

TEST_F(PalmSendTest, Unpair) {
  PairDevices();
  a_.engine->Unpair(b_.local.id);
  EXPECT_TRUE(
      base::test::RunUntil([&] { return b_.unpaired == a_.local.id; }));
  EXPECT_EQ(SendStatus::kUnpaired, SendLink(b_, a_));
}

TEST_F(PalmSendTest, SendSeveralFiles) {
  PairDevices();
  const std::string big = base::RandBytesAsString(3 * 1024 * 1024 + 17);
  ASSERT_TRUE(base::CreateDirectory(in_));
  ASSERT_TRUE(base::WriteFile(in_.AppendASCII("a.txt"), "existing"));
  a_.engine->SendFiles(7, b_.local.id,
                       {MakeFile("a.txt", "hello"), MakeFile("empty.bin", ""),
                        MakeFile("big.bin", big)});
  ASSERT_TRUE(WaitForIncoming(b_));
  EXPECT_EQ(3, b_.incoming->file_count);
  EXPECT_EQ("a.txt", b_.incoming->name);
  EXPECT_EQ(static_cast<int64_t>(big.size() + 5), b_.incoming->total_bytes);
  b_.engine->Accept(b_.incoming->id, in_);
  ASSERT_TRUE(WaitForFinish(a_));
  ASSERT_TRUE(WaitForFinish(b_));
  EXPECT_EQ(TransferState::kDone, a_.transfer->state);
  EXPECT_EQ(TransferState::kDone, b_.transfer->state);
  EXPECT_EQ(b_.transfer->total_bytes, b_.transfer->done_bytes);
  std::string contents;
  // Nothing is overwritten.
  EXPECT_TRUE(base::ReadFileToString(in_.AppendASCII("a.txt"), &contents));
  EXPECT_EQ("existing", contents);
  EXPECT_TRUE(base::ReadFileToString(in_.AppendASCII("a (1).txt"), &contents));
  EXPECT_EQ("hello", contents);
  EXPECT_TRUE(base::ReadFileToString(in_.AppendASCII("big.bin"), &contents));
  EXPECT_TRUE(big == contents);
  EXPECT_TRUE(base::ReadFileToString(in_.AppendASCII("empty.bin"), &contents));
  EXPECT_EQ("", contents);
}

TEST_F(PalmSendTest, RejectFiles) {
  PairDevices();
  a_.engine->SendFiles(1, b_.local.id, {MakeFile("a.txt", "hello")});
  ASSERT_TRUE(WaitForIncoming(b_));
  b_.engine->Cancel(b_.incoming->id);
  ASSERT_TRUE(WaitForFinish(a_));
  EXPECT_EQ(TransferState::kRejected, a_.transfer->state);
  EXPECT_EQ(TransferState::kRejected, b_.transfer->state);
  EXPECT_FALSE(base::PathExists(in_));
}

TEST_F(PalmSendTest, CancelWhileWaitingWithdrawsTheRequest) {
  PairDevices();
  a_.engine->SendFiles(1, b_.local.id, {MakeFile("a.txt", "hello")});
  ASSERT_TRUE(WaitForIncoming(b_));
  a_.engine->Cancel(1);
  ASSERT_TRUE(WaitForFinish(b_));
  EXPECT_EQ(TransferState::kCanceled, a_.transfer->state);
  EXPECT_EQ(TransferState::kCanceled, b_.transfer->state);
}

TEST_F(PalmSendTest, CancelMidwayLeavesNothingBehind) {
  PairDevices();
  a_.engine->SendFiles(
      1, b_.local.id,
      {MakeFile("big.bin", std::string(64 * 1024 * 1024, 'x'))});
  ASSERT_TRUE(WaitForIncoming(b_));
  // Loopback is fast: cancel right from the first progress report.
  b_.on_progress = base::BindOnce(&Engine::Cancel,
                                  base::Unretained(a_.engine.get()), 1);
  b_.engine->Accept(b_.incoming->id, in_);
  ASSERT_TRUE(WaitForFinish(b_));
  EXPECT_EQ(TransferState::kFailed, b_.transfer->state);
  EXPECT_TRUE(base::test::RunUntil([&] { return base::IsDirectoryEmpty(in_); }));
}

#if BUILDFLAG(IS_POSIX)
TEST_F(PalmSendTest, BigFilesDontUseMuchMemory) {
  PairDevices();
  OutgoingFile file;
  file.path = out_.AppendASCII("huge.bin");
  file.name = "huge.bin";
  constexpr int64_t kSize = int64_t{256} << 20;
  {
    base::File sparse(file.path,
                      base::File::FLAG_CREATE | base::File::FLAG_WRITE);
    ASSERT_TRUE(sparse.SetLength(kSize));
  }
  a_.engine->SendFiles(1, b_.local.id, {file});
  ASSERT_TRUE(WaitForIncoming(b_));
  auto metrics = base::ProcessMetrics::CreateCurrentProcessMetrics();
  const size_t before = metrics->GetMallocUsage();
  size_t peak = before;
  b_.engine->Accept(b_.incoming->id, in_);
  ASSERT_TRUE(base::test::RunUntil([&] {
    peak = std::max(peak, metrics->GetMallocUsage());
    return b_.transfer && b_.transfer->finished();
  }));
  EXPECT_EQ(TransferState::kDone, b_.transfer->state);
  EXPECT_EQ(kSize, base::GetFileSize(in_.AppendASCII("huge.bin")).value_or(0));
  EXPECT_LT(peak - before, 32u * 1024 * 1024);
}
#endif

TEST(PalmSendCryptoTest, FramesCantBeReplayedOrModified) {
  Key key = {1, 2, 3};
  const std::vector<uint8_t> plain = {1, 2, 3};
  const std::vector<uint8_t> aad = {9};
  std::vector<uint8_t> first(plain.size() + FrameCipher::kOverhead);
  std::vector<uint8_t> second(first.size());
  FrameCipher seal(key);
  ASSERT_TRUE(seal.Seal(plain, aad, first));
  ASSERT_TRUE(seal.Seal(plain, aad, second));
  EXPECT_NE(first, second);
  FrameCipher open(key);
  EXPECT_EQ(plain, open.Open(first, aad));
  EXPECT_FALSE(open.Open(first, aad));
  FrameCipher tampered(key);
  first[0] ^= 1;
  EXPECT_FALSE(tampered.Open(first, aad));
}

TEST(PalmSendCryptoTest, FileNames) {
  EXPECT_EQ("passwd", SanitizeFileName("../../etc/passwd").AsUTF8Unsafe());
  EXPECT_EQ("evil.exe",
            SanitizeFileName("C:\\Windows\\evil.exe").AsUTF8Unsafe());
  EXPECT_EQ("Zdjęcie 1.jpg", SanitizeFileName("Zdjęcie 1.jpg").AsUTF8Unsafe());
  for (const char* name : {"", ".", "..", "/", "a/", ".bashrc", "a\nb"}) {
    const std::string safe = SanitizeFileName(name).AsUTF8Unsafe();
    EXPECT_FALSE(safe.empty()) << name;
    EXPECT_NE('.', safe[0]) << name;
    EXPECT_EQ(std::string::npos, safe.find_first_of("/\\\n")) << name;
  }
}

}  // namespace
}  // namespace palmsend
