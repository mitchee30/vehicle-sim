#include <iostream>
#include <vector>
#include "alert.h"
#include <thread>
#include <chrono>
#include <mutex>
#include <atomic>
#include <condition_variable>


std::atomic<bool> running{true};
std::mutex coutMutex;
std::vector<VehicleSignal> buffer;
std::condition_variable cv;




void runSensor(std::string name, int periodMs) {
    int i = 0;
    while(running) {
        VehicleSignal s{name, 50.0 + i, i * periodMs};
    {   
        std::lock_guard<std::mutex> lock(coutMutex);
        buffer.push_back(s);       
    }
    cv.notify_one();
        i++;
        std::this_thread::sleep_for(std::chrono::milliseconds(periodMs));
    }
}

// int main() {
//     std::vector<VehicleSignal> signals = {
//         {"battery_temp", 45.0, 0},
//         {"vehicle_speed", 80.0, 100},
//         {"battery_temp", 65.0, 200},
//     };

//     for (const VehicleSignal& s : signals) {
//         std::cout << "[" << s.timestampMs << " ms] " << s.name << " = " << s.value;
//         if (shouldAlert(s)) {
//             std::cout << "  <-- ALERT";
//         }
//         std::cout << std::endl;
//     }
//     return 0;
// }

void consumer() {
    while(running) {
        std::unique_lock<std::mutex> lock(coutMutex);
        cv.wait(lock, [] { return !buffer.empty() || ! running;});

        while(!buffer.empty()) {
            VehicleSignal s = buffer.front();
            buffer.erase(buffer.begin());
            lock.unlock();
            std::cout << s.name << " = " << s.value << std::endl;
            lock.lock();
        }
    }
}

int main() {
    
    std::thread t1(runSensor, "vehicle_speed", 100);
    std::thread t2(runSensor, "battery_temp", 1000);
    std::thread t3(runSensor, "engine_rpm", 200);
    std::thread tc(consumer);

    std::this_thread::sleep_for(std::chrono::seconds(3));
    running = false;
    cv.notify_all();

    t1.join();
    t2.join();
    t3.join();
    tc.join();

    std::cout<< "Buffer size" << buffer.size() <<std::endl;
    return 0;
}