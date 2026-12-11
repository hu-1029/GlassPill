#include <gp/base/core/strings.h>
#include <gp/base/ipc/message_pipe.h>

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <objbase.h>
#include <string>
#include <thread>
#include <vector>

namespace
{

using gp::base::core::FormatGuid;
using gp::base::ipc::kMaxPipeMessageBytes;
using gp::base::ipc::PipeClient;
using gp::base::ipc::PipeConnection;
using gp::base::ipc::PipeServer;

std::wstring MakeTestPipeName()
{
    GUID guid = {};
    EXPECT_TRUE(SUCCEEDED(::CoCreateGuid(&guid)));
    return L"Local\\GlassPill.Test." + FormatGuid(guid);
}

TEST(MessagePipeTest, EchoOneByteMax64KilobytesAndRejectOversized)
{
    const std::wstring pipeName = MakeTestPipeName();

    PipeServer server;
    ASSERT_TRUE(SUCCEEDED(server.Listen(pipeName)));
    EXPECT_TRUE(server.IsListening());

    // 同名管道防抢注校验：第二个服务端实例尝试绑定同一名称必须被拒绝
    PipeServer duplicateServer;
    EXPECT_TRUE(FAILED(duplicateServer.Listen(pipeName)));

    std::thread serverWorker([&]() noexcept {
        auto connRes = server.Accept(5000U);
        EXPECT_TRUE(connRes.Ok());
        if (connRes.Failed())
        {
            return;
        }

        PipeConnection conn = std::move(connRes).Value();
        for (;;)
        {
            auto msgRes = conn.Receive(5000U);
            if (msgRes.Failed())
            {
                break;
            }
            EXPECT_TRUE(SUCCEEDED(conn.Send(msgRes.Value(), 5000U)));
        }
    });

    auto clientRes = PipeClient::Connect(pipeName, 5000U);
    ASSERT_TRUE(clientRes.Ok());
    PipeConnection client = std::move(clientRes).Value();
    ASSERT_TRUE(client.IsValid());

    // 1. 1 字节消息回显
    const std::vector<std::byte> oneByte = {std::byte{0x5A}};
    ASSERT_TRUE(SUCCEEDED(client.Send(oneByte, 5000U)));
    auto oneByteEcho = client.Receive(5000U);
    ASSERT_TRUE(oneByteEcho.Ok());
    EXPECT_EQ(oneByteEcho.Value(), oneByte);

    // 2. 64KB（65536 字节）上限边界消息回显
    std::vector<std::byte> maxPayload(kMaxPipeMessageBytes);
    for (size_t i = 0U; i < maxPayload.size(); ++i)
    {
        maxPayload[i] = static_cast<std::byte>((i * 131U + 17U) & 0xFFU);
    }
    ASSERT_TRUE(SUCCEEDED(client.Send(maxPayload, 5000U)));
    auto maxEcho = client.Receive(5000U);
    ASSERT_TRUE(maxEcho.Ok());
    EXPECT_EQ(maxEcho.Value(), maxPayload);

    // 3. 超限（64KB + 1 字节）必须报错，且未写入管道因此不会破坏后续正常通信
    const std::vector<std::byte> oversizedPayload(kMaxPipeMessageBytes + 1U, std::byte{0xAB});
    const HRESULT oversizedHr = client.Send(oversizedPayload, 5000U);
    EXPECT_TRUE(FAILED(oversizedHr));
    EXPECT_EQ(oversizedHr, HRESULT_FROM_WIN32(ERROR_MESSAGE_EXCEEDS_MAX_SIZE));

    // 超限拒绝后连接依然健康可用
    const std::vector<std::byte> followUp = {std::byte{0xC3}};
    ASSERT_TRUE(SUCCEEDED(client.Send(followUp, 5000U)));
    auto followUpEcho = client.Receive(5000U);
    ASSERT_TRUE(followUpEcho.Ok());
    EXPECT_EQ(followUpEcho.Value(), followUp);

    client.Close();
    serverWorker.join();
    server.Close();
}

TEST(MessagePipeTest, AcceptAndReceiveTimeoutRecoverCleanly)
{
    const std::wstring pipeName = MakeTestPipeName();

    PipeServer server;
    ASSERT_TRUE(SUCCEEDED(server.Listen(pipeName)));

    // 无客户端连接时 Accept 超时返回 WAIT_TIMEOUT，且服务端仍可继续接受后续客户端
    auto timeoutAccept = server.Accept(20U);
    EXPECT_TRUE(timeoutAccept.Failed());
    EXPECT_EQ(timeoutAccept.Error(), HRESULT_FROM_WIN32(WAIT_TIMEOUT));

    auto clientRes = PipeClient::Connect(pipeName, 2000U);
    ASSERT_TRUE(clientRes.Ok());
    auto serverConnRes = server.Accept(2000U);
    ASSERT_TRUE(serverConnRes.Ok());

    PipeConnection client = std::move(clientRes).Value();
    PipeConnection serverConn = std::move(serverConnRes).Value();

    // 尚无数据到达时 Receive 超时取消不应破坏流边界
    auto timeoutRecv = serverConn.Receive(20U);
    EXPECT_TRUE(timeoutRecv.Failed());
    EXPECT_EQ(timeoutRecv.Error(), HRESULT_FROM_WIN32(WAIT_TIMEOUT));
    EXPECT_TRUE(serverConn.IsValid());

    const std::vector<std::byte> payload = {std::byte{0x11}, std::byte{0x22}, std::byte{0x33}};
    ASSERT_TRUE(SUCCEEDED(client.Send(payload, 2000U)));
    auto validRecv = serverConn.Receive(2000U);
    ASSERT_TRUE(validRecv.Ok());
    EXPECT_EQ(validRecv.Value(), payload);
}

} // namespace
