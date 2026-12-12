#pragma once
#include "../../shared.hpp"

#include <memory>
#include <vector>

// run against test-shipping.lua, not part of the default run
inline std::vector<std::shared_ptr<CTestCase>> shippingTestCases;

#ifndef INCLUDED_FROM_MAIN
// What this group of tests is called
#define TEST_GROUP_NAME "shipping"
// Where our group's test cases will be stored
#define GROUP_TEST_CASE_STORAGE shippingTestCases
#endif // !defined(INCLUDED_FROM_MAIN)
