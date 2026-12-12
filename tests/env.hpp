#pragma once

#include <agrb/device.hpp>

struct enviroment
{
    agrb::device d;
    agrb::device_runtime_data rd;
};

void init_environment(enviroment& env);