#include <QtTest>

#include "TestRegistry.h"
#include "aw/Fel.h"
#include "usb/MockTransport.h"

namespace {

QByteArray okResponse()
{
    return QByteArray(8, '\0');
}

QByteArray versionPayload(quint32 protocol = 0x0001, quint32 id = 0x1689)
{
    QByteArray payload;
    payload += QByteArrayLiteral("AWUSBFEX");
    // soc_id is stored in the high 16 bits of the word at offset 8.
    payload += gf::proto::u32le(id << 8);
    payload += gf::proto::u32le(0x00000001);
    payload += gf::proto::u32le(protocol);
    payload += gf::proto::u32le(0x00042200);
    payload += QByteArray(8, '\0');
    return payload;
}

QByteArray awusAck()
{
    return QByteArrayLiteral("AWUS") + QByteArray(9, '\0');
}

void installFelReplies(gf::usb::MockTransport& transport,
                       const QByteArray& status = okResponse())
{
    transport.setWriteHook([status](const QByteArray& frame) -> QByteArray {
        if (frame.size() != int(gf::aw::kUsbRequestSize)
            || !frame.startsWith(QByteArrayLiteral("AWUC")))
            return {};
        const quint8 type = quint8(frame.at(16));
        const quint32 length = gf::proto::readU32le(frame, 8);
        if (type == gf::aw::kUsbWrite) {
            return awusAck();
        }
        if (type == gf::aw::kUsbRead && length == gf::aw::kVersionSize) {
            return versionPayload() + awusAck();
        }
        if (type == gf::aw::kUsbRead && length == gf::aw::kResponseSize) {
            return status + awusAck();
        }
        return {};
    });
}

} // namespace

class TestFel : public QObject {
    Q_OBJECT

private slots:
    void requestEncodeLayout()
    {
        const QByteArray raw = gf::aw::encodeRequest(gf::aw::kWrite, 0x1000, 0x40000000);
        QCOMPARE(raw.size(), int(gf::aw::kRequestSize));
        const gf::aw::Request request = gf::aw::Request::decode(raw);
        QCOMPARE(request.request, gf::aw::kWrite);
        QCOMPARE(request.length, quint32(0x1000));
        QCOMPARE(request.address, quint32(0x40000000));
        QCOMPARE(request.reserved, quint32(0));
    }

    void responseDecode()
    {
        const QByteArray raw = gf::proto::u32le(0) + gf::proto::u32le(7);
        const auto response = gf::aw::Response::decode(raw);
        QVERIFY(response.valid);
        QVERIFY(response.ok());
        QCOMPARE(response.tag, quint32(7));

        const auto failure = gf::aw::Response::decode(gf::proto::u32le(5));
        QVERIFY(failure.valid);
        QVERIFY(!failure.ok());
        QCOMPARE(failure.status, quint32(5));

        QVERIFY(!gf::aw::Response::decode(QByteArray(2, '\0')).valid);
    }

    void versionParsing()
    {
        const auto info = gf::aw::parseVersion(versionPayload());
        QVERIFY2(info.valid, qPrintable(info.error));
        QCOMPARE(info.magic, QStringLiteral("AWUSBFEX"));
        QCOMPARE(info.version, quint32(0x0001));
        QCOMPARE(info.id, quint32(0x1689));
        QCOMPARE(gf::aw::socName(info.id), QStringLiteral("A64"));

        auto bad = versionPayload();
        bad[0] = 'X';
        const auto invalid = gf::aw::parseVersion(bad);
        QVERIFY(!invalid.valid);
        QVERIFY(!invalid.error.isEmpty());
    }

    void helloFlow()
    {
        gf::usb::MockTransport transport;
        installFelReplies(transport);

        gf::aw::Client client(transport);
        gf::aw::VersionInfo info;
        info = client.hello();
        QVERIFY2(info.valid, qPrintable(info.error));
        QCOMPARE(info.id, quint32(0x1689));

        // AWUC write frame, 16-byte FEL request, AWUC read frame(32),
        // AWUC read frame(8) for status.
        QCOMPARE(transport.writes().size(), 4);
        const auto request = gf::aw::Request::decode(transport.writes()[1]);
        QCOMPARE(request.request, gf::aw::kHello);
        QCOMPARE(request.length, quint32(0));
    }

    void helloToleratesFfffVersionStatus()
    {
        gf::usb::MockTransport transport;
        installFelReplies(transport, gf::proto::u32le(0xFFFF) + QByteArray(4, '\0'));
        gf::aw::Client client(transport);
        const auto info = client.hello();
        QVERIFY2(info.valid, qPrintable(info.error));
        QCOMPARE(info.id, quint32(0x1689));
    }

    void helloRejectsDegradedPayload()
    {
        gf::usb::MockTransport transport;
        transport.setWriteHook([](const QByteArray& frame) -> QByteArray {
            if (frame.size() == int(gf::aw::kUsbRequestSize)
                && frame.startsWith(QByteArrayLiteral("AWUC"))) {
                const quint8 type = quint8(frame.at(16));
                if (type == gf::aw::kUsbWrite) return awusAck();
                if (type == gf::aw::kUsbRead) return QByteArray(16, '\0');
            }
            return {};
        });
        gf::aw::Client client(transport);
        bool threw = false;
        try {
            client.hello();
        } catch (const std::exception& error) {
            threw = true;
            QVERIFY(QString::fromUtf8(error.what()).contains(QStringLiteral("降级")));
        }
        QVERIFY(threw);
    }

    void readFlow()
    {
        gf::usb::MockTransport transport;
        const QByteArray memory(64, '\x42');
        transport.queueRead(awusAck());       // FEL request ACK
        transport.queueRead(memory);          // read payload
        transport.queueRead(awusAck());       // trailing ACK
        transport.queueRead(okResponse());    // status
        transport.queueRead(awusAck());       // status ACK

        gf::aw::Client client(transport);
        const QByteArray data = client.read(0x40000000, 64);
        QCOMPARE(data, memory);
        const auto request = gf::aw::Request::decode(transport.writes().at(1));
        QCOMPARE(request.request, gf::aw::kRead);
        QCOMPARE(request.length, quint32(64));
        QCOMPARE(request.address, quint32(0x40000000));
    }

    void writeChunkingFlow()
    {
        gf::usb::MockTransport transport;
        for (int i = 0; i < 2; ++i) {
            transport.queueRead(awusAck());    // FEL request ACK
            transport.queueRead(awusAck());    // data ACK
            transport.queueRead(okResponse()); // status
            transport.queueRead(awusAck());    // status ACK
        }

        const QByteArray data(int(gf::aw::kMaxChunk) + 100, '\x55');
        gf::aw::Client client(transport);
        client.write(0x50000000, data, gf::aw::kMaxChunk);

        // Each chunk is: AWUC write, 16B FEL request, AWUC write,
        // payload, AWUC read(status). Two chunks => 10 writes.
        QCOMPARE(transport.writes().size(), 10);
        const auto first = gf::aw::Request::decode(transport.writes()[1]);
        QCOMPARE(first.request, gf::aw::kWrite);
        QCOMPARE(first.length, quint32(gf::aw::kMaxChunk));
        QCOMPARE(first.address, quint32(0x50000000));
        QCOMPARE(transport.writes()[3], data.left(int(gf::aw::kMaxChunk)));

        const auto second = gf::aw::Request::decode(transport.writes()[6]);
        QCOMPARE(second.request, gf::aw::kWrite);
        QCOMPARE(second.length, quint32(100));
        QCOMPARE(second.address, quint32(0x50000000 + gf::aw::kMaxChunk));
        QCOMPARE(transport.writes()[8], data.mid(int(gf::aw::kMaxChunk)));
    }

    void execFlow()
    {
        gf::usb::MockTransport transport;
        transport.queueRead(awusAck());
        transport.queueRead(okResponse());
        transport.queueRead(awusAck());
        gf::aw::Client client(transport);
        client.exec(0x40000000);
        const auto request = gf::aw::Request::decode(transport.writes().at(1));
        QCOMPARE(request.request, gf::aw::kExec);
        QCOMPARE(request.address, quint32(0x40000000));
    }

    void failedStatusThrows()
    {
        gf::usb::MockTransport transport;
        transport.queueRead(awusAck());
        transport.queueRead(gf::proto::u32le(9) + QByteArray(4, '\0'));
        transport.queueRead(awusAck());
        gf::aw::Client client(transport);
        bool threw = false;
        try {
            client.exec(0);
        } catch (const std::exception& error) {
            threw = true;
            QVERIFY(QString::fromUtf8(error.what()).contains(QStringLiteral("FEL 命令")));
        }
        QVERIFY(threw);
    }

    void missingResponseIsReadable()
    {
        gf::usb::MockTransport transport;
        gf::aw::Client client(transport);
        bool threw = false;
        try {
            client.exec(0);
        } catch (const std::exception& error) {
            threw = true;
            QVERIFY(QString::fromUtf8(error.what()).contains(QStringLiteral("FEL")));
        }
        QVERIFY(threw);
    }

    void unknownSocNameIsHex()
    {
        const QString name = gf::aw::socName(0xDEADBEEF);
        QVERIFY(name.contains(QStringLiteral("deadbeef")));
    }
};

#include "test_fel.moc"
GF_TEST_CLASS(TestFel)
