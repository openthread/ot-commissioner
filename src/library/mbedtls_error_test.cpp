/*
 *    Copyright (c) 2026, The OpenThread Commissioner Authors.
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
 *   This file defines test cases for converting mbedtls errors to OT Commissioner errors.
 */

#include "library/mbedtls_error.hpp"

#include <gtest/gtest.h>

#include "mbedtls/cipher.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/ssl.h"

namespace ot {

namespace commissioner {

TEST(MbedtlsErrorTest, NoErrorIsNone) { EXPECT_EQ(ErrorFromMbedtlsError(0), ErrorCode::kNone); }

TEST(MbedtlsErrorTest, SslTimeoutIsTimeout)
{
    EXPECT_EQ(ErrorFromMbedtlsError(MBEDTLS_ERR_SSL_TIMEOUT), ErrorCode::kTimeout);
}

TEST(MbedtlsErrorTest, OtherSslAndCipherErrorsAreSecurity)
{
    EXPECT_EQ(ErrorFromMbedtlsError(MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE), ErrorCode::kSecurity);
    EXPECT_EQ(ErrorFromMbedtlsError(MBEDTLS_ERR_CIPHER_AUTH_FAILED), ErrorCode::kSecurity);
}

TEST(MbedtlsErrorTest, NetErrorsAreIOError)
{
    EXPECT_EQ(ErrorFromMbedtlsError(MBEDTLS_ERR_NET_CONNECT_FAILED), ErrorCode::kIOError);
    EXPECT_EQ(ErrorFromMbedtlsError(MBEDTLS_ERR_NET_RECV_FAILED), ErrorCode::kIOError);
}

TEST(MbedtlsErrorTest, WantReadIsIOBusy)
{
    EXPECT_EQ(ErrorFromMbedtlsError(MBEDTLS_ERR_SSL_WANT_READ), ErrorCode::kIOBusy);
}

} // namespace commissioner

} // namespace ot
