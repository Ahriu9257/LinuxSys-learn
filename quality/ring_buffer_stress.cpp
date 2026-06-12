#include "sensorcore/RingBuffer.h"

#include <atomic>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>
#include <thread>

namespace
{

bool parse_positive_int(const std::string& text, int* value)
{
    char* end = nullptr;
    const long parsed = std::strtol(text.c_str(), &end, 10);
    if (end == text.c_str() || *end != '\0' || parsed <= 0 || parsed > std::numeric_limits<int>::max())
    {
        return false;
    }
    *value = static_cast<int>(parsed);
    return true;
}

} // namespace

int main(int argc, char* argv[])
{
    int iterations = 50000;
    if (argc == 3 && std::string(argv[1]) == "--iterations")
    {
        if (!parse_positive_int(argv[2], &iterations))
        {
            std::cerr << "--iterations requires a positive integer\n";
            return 2;
        }
    }
    else if (argc != 1)
    {
        std::cerr << "usage: ring_buffer_stress [--iterations N]\n";
        return 2;
    }

    sensorcore::RingBuffer<int> buffer(64);
    std::atomic<bool> running(true);

    std::thread producer([&] {
        for (int i = 0; i < iterations; ++i)
        {
            buffer.push(i);
        }
        running.store(false);
    });

    std::thread consumer1([&] {
        while (running.load())
        {
            const std::vector<int> copy = buffer.snapshot();
            (void)copy;
        }
    });

    std::thread consumer2([&] {
        while (running.load())
        {
            const std::vector<int> copy = buffer.latest(8);
            (void)copy;
        }
    });

    producer.join();
    consumer1.join();
    consumer2.join();

    std::cout << "Final buffer size: " << buffer.size() << '\n';
    return buffer.size() <= buffer.capacity() ? 0 : 1;
}
