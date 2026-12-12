#include "session_store.hpp"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QTemporaryDir>
#include <cstdlib>
#include <iostream>

using namespace twitchstats;
static void require(bool ok, const char *message)
{
    if (!ok) { std::cerr << message << '\n'; std::exit(1); }
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir directory;
    require(directory.isValid(), "temporary directory");
    SessionStore store(directory.path());
    SessionStats original;
    require(original.beginSession("account-1", "stream-1", 1000, 10000), "session begins");
    require(original.sample(10, 10000), "first observation");
    require(original.sample(20, 25000), "second observation");
    original.markViewerGap();
    require(original.sample(30, 40000), "observation after short explicit gap");
    Event gift; gift.id = "gift-event-1"; gift.type = EventType::Gift; gift.atMs = 30000; gift.amount = 10;
    require(original.event(gift), "gift applied");
    QString error;
    require(store.save(original, &error), "atomic save");
    SessionStats resumed;
    require(store.load("account-1", "stream-1", resumed, &error), "load saved session");
    require(resumed.state().giftedSubscriptions == 10, "gift count survives restart");
    require(!resumed.event(gift), "duplicate after restart does not change totals");
    require(resumed.state().hasViewerGaps && resumed.state().hasEventGaps, "restart marks coverage gaps");
    require(resumed.state().viewerSamples.back().breakBefore, "short graph gap survives restart");
    require(resumed.sample(40, 55000), "resume sample");
    require(resumed.observedDurationMs() == 15000, "no interpolation over restart");
    require(resumed.average().value_or(-1) == 10.0, "time weighted sampled average remains correct");
    require(!store.load("account-2", "stream-1", resumed), "accounts stay isolated");
    auto malformed = SessionStore::encode(original.state());
    malformed["giftedSubscriptions"] = "-1";
    State rejected;
    require(!SessionStore::decode(malformed, rejected), "negative quantity rejected");
    malformed = SessionStore::encode(original.state());
    malformed["viewerSamples"] = QJsonArray{QJsonArray{"10000", 1.25, false}};
    require(!SessionStore::decode(malformed, rejected), "fractional count rejected");
    const auto files = QDir(directory.path()).entryList({"*.json"}, QDir::Files);
    require(files.size() == 1, "single atomic checkpoint");
    QFile corrupt(QDir(directory.path()).filePath(files[0]));
    require(corrupt.open(QIODevice::WriteOnly), "open checkpoint for corruption test");
    corrupt.write("{broken"); corrupt.close();
    require(!store.load("account-1", "stream-1", resumed), "corrupt state refused");
    require(resumed.state().giftedSubscriptions == 10, "bad load leaves current state untouched");
    std::cout << "session_store_test: persistence, deduplication, account isolation, gaps and corruption passed\n";
}
