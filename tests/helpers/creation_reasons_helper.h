//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <gtest/gtest.h>

#include <future>
#include <string>
#include <utility>

#include "datastore_records_helper.h"
#include "datastores/datastore.h"
#include "global_io_context.h"

// A caller tells a name that is taken from a store that failed by the reason alone, whatever the driver.
inline void expect_only_a_taken_name_exists(athenasip::datastores::Datastore& driver, const std::string& suffix) {
  using athenasip::plugins::Reason;
  using athenasip::plugins::Status;

  const auto on = athenasip::detail::get_global_io_context().get_executor();
  const auto asked = [](const auto& create) {
    std::promise<Status> answer;
    create([&answer](Status status) { answer.set_value(std::move(status)); });
    return answer.get_future().get();
  };
  const auto twice = [&asked](const auto& create) {
    const auto first = asked(create);
    EXPECT_TRUE(first.ok) << first.error;
    const auto again = asked(create);
    EXPECT_FALSE(again.ok);
    EXPECT_EQ(again.reason, Reason::exists) << again.error;
  };

  twice([&](auto handler) { driver.realm_create(on, stored::realm("taken-" + suffix), handler); });
  twice([&](auto handler) { driver.subscriber_create(on, stored::subscriber(1, "sip:taken@" + suffix), handler); });
  twice([&](auto handler) { driver.user_create(on, stored::user("taken-" + suffix), handler); });
  twice([&](auto handler) { driver.trunk_create(on, stored::trunk("taken-" + suffix), handler); });

  for (const auto& malformed :
       {asked([&](auto handler) { driver.realm_create(on, nullptr, handler); }), asked([&](auto handler) { driver.user_create(on, nullptr, handler); })}) {
    EXPECT_FALSE(malformed.ok);
    EXPECT_NE(malformed.reason, Reason::exists);
  }
}
