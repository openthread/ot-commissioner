/*
 *    Copyright (c) 2020, The OpenThread Commissioner Authors.
 *    All rights reserved.
 *
 *    Redistribution and use in source and binary forms, with or without
 *    modification, are permitted provided that the following conditions are met:
 *    1. Redistributions of source code must retain the above copyright
 *       notice, this list of conditions and the following disclaimer.
 *    2. Redistributions in binary form must reproduce the above copyright
 *       notice, this list of conditions and the following disclaimer in the
 *       documentation and/or other materials provided with the distribution.
 *    3. Neither the name of the copyright holder nor the
 *       names of its contributors may be used to endorse or promote products
 *       derived from this software without specific prior written permission.
 *
 *    THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 *    AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 *    IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 *    ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
 *    LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 *    CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 *    SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 *    INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 *    CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 *    ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 *    POSSIBILITY OF SUCH DAMAGE.
 */

/**
 * @file
 *   This file defines test cases of CommissionerSafe.
 *
 */

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdint.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <tuple>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "gmock/gmock.h"
#include "gtest/gtest.h"

#include "commissioner/commissioner.hpp"
#include "commissioner/defines.hpp"
#include "commissioner/error.hpp"
#include "common/address.hpp"
#include "library/commissioner_safe.hpp"
#include "library/commissioner_test_peer.hpp"
#include "library/joiner_session.hpp"

using testing::ContainerEq;

namespace ot {

namespace commissioner {

TEST(CommissionerSafeTest, StopImmediatelyAfterStarting)
{
    CommissionerHandler dummyHandler;

    Config config;
    config.mEnableCcm = false;
    config.mPSKc = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};

    // This creates an CommissionerSafe instance.
    auto commissioner = Commissioner::Create(dummyHandler);
    EXPECT_NE(commissioner, nullptr);
    EXPECT_EQ(commissioner->Init(config), ErrorCode::kNone);
}

TEST(CommissionerSafeTest, ConcurrentInstancesInMultipleThreads)
{
    class NullLogger : public Logger
    {
    public:
        void Log(LogLevel, const std::string &, const std::string &) override {}
    };

    constexpr int kNumThreads    = 8;
    constexpr int kNumIterations = 10;

    std::atomic<int>         numInitialized{0};
    std::vector<std::thread> threads;

    for (int i = 0; i < kNumThreads; ++i)
    {
        threads.emplace_back([&numInitialized]() {
            for (int j = 0; j < kNumIterations; ++j)
            {
                CommissionerHandler dummyHandler;
                Config              config;

                config.mEnableCcm = false;
                config.mPSKc      = ByteArray(16);
                config.mLogger    = std::make_shared<NullLogger>();

                auto commissioner = Commissioner::Create(dummyHandler);

                if (commissioner != nullptr && commissioner->Init(config) == ErrorCode::kNone)
                {
                    ++numInitialized;
                }
            }
        });
    }

    for (auto &thread : threads)
    {
        thread.join();
    }

    EXPECT_EQ(numInitialized, kNumThreads * kNumIterations);
}

TEST(CommissionerSafeTest, ShouldRunAllRequestsQueuedWhileEventLoopIsBusy)
{
    // Requests queued while the event loop thread is busy activate the invoke
    // event only once. If only one of them ran per activation, the request
    // queued by the destructor to stop the event loop would be left behind and
    // the destructor would block until the invoke event times out (24 hours).
    constexpr auto kTimeout = std::chrono::seconds(10);

    auto              done       = std::make_shared<std::promise<void>>();
    std::future<void> doneFuture = done->get_future();

    std::thread thread([done]() {
        CommissionerHandler           dummyHandler;
        Config                        config;
        std::shared_ptr<Commissioner> commissioner = Commissioner::Create(dummyHandler);
        std::promise<void>            busy;
        std::promise<void>            release;
        std::future<void>             releaseFuture = release.get_future();
        Error                         error;

        config.mEnableCcm = false;
        config.mPSKc      = ByteArray(16);

        error = commissioner->Init(config);
        EXPECT_EQ(error, ErrorCode::kNone);

        if (error == ErrorCode::kNone)
        {
            // The handler is called in the event loop thread right away since
            // the commissioner is not connected.
            commissioner->GetActiveDataset(
                [&busy, &releaseFuture](const ActiveOperationalDataset *, Error) {
                    busy.set_value();
                    releaseFuture.wait();
                },
                0xFFFF);
            busy.get_future().wait();

            commissioner->Disconnect();
            commissioner->CancelRequests();
            release.set_value();
        }

        commissioner.reset();
        done->set_value();
    });

    if (doneFuture.wait_for(kTimeout) == std::future_status::ready)
    {
        thread.join();
    }
    else
    {
        // Leak the blocked thread so that the test fails instead of hanging.
        thread.detach();
        FAIL() << "the commissioner was not destroyed within " << kTimeout.count() << " seconds";
    }
}

TEST(CommissionerSafeTest, ShouldCancelPendingConnectFromAnotherThread)
{
    constexpr auto kTimeout = std::chrono::seconds(10);

    // A border agent that never answers, so the DTLS handshake stays pending.
    struct SocketGuard
    {
        ~SocketGuard()
        {
            if (mFd >= 0)
            {
                close(mFd);
            }
        }
        int mFd;
    } silentAgentGuard{socket(AF_INET, SOCK_DGRAM, 0)};
    int         silentAgent = silentAgentGuard.mFd;
    sockaddr_in agentAddr{};
    socklen_t   agentAddrLen = sizeof(agentAddr);
    timeval     recvTimeout{static_cast<time_t>(kTimeout.count()), 0};

    ASSERT_GE(silentAgent, 0);
    agentAddr.sin_family      = AF_INET;
    agentAddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    agentAddr.sin_port        = 0;
    ASSERT_EQ(bind(silentAgent, reinterpret_cast<sockaddr *>(&agentAddr), sizeof(agentAddr)), 0);
    ASSERT_EQ(getsockname(silentAgent, reinterpret_cast<sockaddr *>(&agentAddr), &agentAddrLen), 0);
    ASSERT_EQ(setsockopt(silentAgent, SOL_SOCKET, SO_RCVTIMEO, &recvTimeout, sizeof(recvTimeout)), 0);

    CommissionerHandler           dummyHandler;
    Config                        config;
    std::shared_ptr<Commissioner> commissioner = Commissioner::Create(dummyHandler);

    config.mEnableCcm = false;
    config.mPSKc      = ByteArray(16);
    ASSERT_EQ(commissioner->Init(config), ErrorCode::kNone);

    uint16_t           agentPort     = ntohs(agentAddr.sin_port);
    std::future<Error> connectResult = std::async(
        std::launch::async, [&commissioner, agentPort]() { return commissioner->Connect("127.0.0.1", agentPort); });

    // Waits for the ClientHello, so that the connect is pending when another
    // thread disconnects.
    uint8_t buf[1500];
    EXPECT_GT(recv(silentAgent, buf, sizeof(buf), 0), 0);

    commissioner->Disconnect();
    // Read while the event loop thread may still be disconnecting, so that
    // ThreadSanitizer checks these reads against the state write.
    EXPECT_EQ(commissioner->GetState(), State::kDisabled);
    EXPECT_FALSE(commissioner->IsActive());

    EXPECT_EQ(connectResult.wait_for(kTimeout), std::future_status::ready);
    EXPECT_EQ(connectResult.get(), ErrorCode::kCancelled);
    EXPECT_EQ(commissioner->GetState(), State::kDisabled);
    EXPECT_FALSE(commissioner->IsActive());
}

TEST(CommissionerSafeTestProxyMode, ShouldBeAbleToReceiveJoinerMessage)
{
    class MockHandler : public CommissionerHandler
    {
    public:
        MOCK_METHOD(void,
                    OnJoinerMessage,
                    (const ByteArray &aJoinerId, uint16_t aPort, const ByteArray &aPayload),
                    (override));
    };

    MockHandler mockHandler;

    Config config;

    config.mEnableCcm = false;
    config.mProxyMode = true;
    config.mPSKc      = ByteArray(8);

    // This creates an CommissionerSafe instance.
    auto commissioner = Commissioner::Create(mockHandler);

    EXPECT_NE(commissioner, nullptr);
    EXPECT_EQ(commissioner->Init(config), ErrorCode::kNone);

    ByteArray joinerId{1, 2, 3, 4, 5, 6, 7, 8};
    ByteArray payload{1, 2, 3};

    EXPECT_CALL(mockHandler, OnJoinerMessage(ContainerEq(joinerId), 5400, ContainerEq(payload))).Times(1);

    auto         &commissionerSafe = static_cast<CommissionerSafe &>(*commissioner);
    JoinerSession session(*CommissionerTestPeer::GetImpl(commissionerSafe), joinerId, std::string(), 12345, 0x1200,
                          Address(), 12344, Address(), 12343);
    session.RecvJoinerDtlsRecords(payload, 5400);
    sleep(1);
}

TEST(CommissionerSafeTestProxyMode, ShouldBeAbleToSendToJoinerIfJoinerSessionExists)
{
    CommissionerHandler dummyHandler;

    Config config;

    config.mEnableCcm = false;
    config.mProxyMode = true;
    config.mPSKc      = ByteArray(8);

    // This creates an CommissionerSafe instance.
    auto commissioner = Commissioner::Create(dummyHandler);

    EXPECT_NE(commissioner, nullptr);
    EXPECT_EQ(commissioner->Init(config), ErrorCode::kNone);

    ByteArray joinerId{1, 2, 3, 4, 5, 6, 7, 8};
    ByteArray payload{1, 2, 3};

    auto &commissionerSafe = static_cast<CommissionerSafe &>(*commissioner);
    auto  impl             = CommissionerTestPeer::GetImpl(commissionerSafe);
    CommissionerTestPeer::GetJoinerSessions(*impl).emplace(
        std::piecewise_construct, std::forward_as_tuple(joinerId),
        std::forward_as_tuple(*impl, joinerId, std::string(), 12345, 0x1200, Address(), 12344, Address(), 12343));

    EXPECT_EQ(commissioner->SendToJoiner(joinerId, 5400, payload), ErrorCode::kNone);
}

TEST(CommissionerSafeTestProxyMode, ShouldFailToSendToJoinerForNotFoundIfJoinerSessionDoesNotExist)
{
    CommissionerHandler dummyHandler;

    Config config;

    config.mEnableCcm = false;
    config.mProxyMode = true;
    config.mPSKc      = ByteArray(8);

    // This creates an CommissionerSafe instance.
    auto commissioner = Commissioner::Create(dummyHandler);

    EXPECT_NE(commissioner, nullptr);
    EXPECT_EQ(commissioner->Init(config), ErrorCode::kNone);

    ByteArray joinerId{1, 2, 3, 4, 5, 6, 7, 8};
    ByteArray payload{1, 2, 3};

    EXPECT_EQ(commissioner->SendToJoiner(joinerId, 5400, payload), ErrorCode::kNotFound);
}
} // namespace commissioner
} // namespace ot
