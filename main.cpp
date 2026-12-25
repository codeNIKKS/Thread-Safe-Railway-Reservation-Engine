#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif

#include <iostream>
#include <chrono>
#include <cstdlib>
#include <random>
#include <atomic>
#include <string>

#if defined(__MINGW32__) && !defined(_GLIBCXX_HAS_GTHREADS)
#include "mingw.thread.h"
#include "mingw.mutex.h"
#include "mingw.condition_variable.h"
#else
#include <thread>
#include <mutex>
#include <condition_variable>
#endif

using namespace std;
using namespace std::chrono;

// --- DEFINITIONS ---
#define MAX_TRAINS 100
#define CAPACITY 500
#define BOOK_MIN 5
#define BOOK_MAX 10
#define MAX_THREADS 20
// GLOBAL CONSTRAINT: Max number of threads allowed to enter the booking system logic
#define MAX_CONCURRENT_ACCESS 5
#define DEFAULT_TIME_SEC 60 // 1 min default

// --- RUNTIME CONFIGURATION ---
int config_threads = MAX_THREADS;
int config_duration_sec = DEFAULT_TIME_SEC;

// --- GLOBAL SHARED RESOURCES ---
// 1. Mutexes for Data Integrity (Fine-grained locking)
std::mutex train_mutex[MAX_TRAINS];
int available_seats[MAX_TRAINS];

// 2. Resources for Global Load Management (Condition Variable Logic)
std::mutex access_mutex; // Protects the access_count
std::condition_variable access_cond; // Signals when an access slot is freed
int active_access_count = 0; // Current number of threads inside the critical region

// 3. Thread Management Variables
std::thread threads[MAX_THREADS];
int num_threads = 0;

// 4. Output Control
std::mutex print_mutex;

// --- TELEMETRY ---
std::atomic<long long> telemetry_total_inquiries{0};
std::atomic<long long> telemetry_total_bookings{0};
std::atomic<long long> telemetry_successful_bookings{0};
std::atomic<long long> telemetry_failed_bookings{0};
std::atomic<long long> telemetry_total_cancellations{0};
std::atomic<long long> telemetry_successful_cancellations{0};
std::atomic<long long> telemetry_failed_cancellations{0};

// --- HELPER FUNCTIONS ---
int get_random_train() {
    thread_local std::mt19937 generator(std::random_device{}() + std::hash<std::thread::id>{}(std::this_thread::get_id()));
    std::uniform_int_distribution<int> distribution(0, MAX_TRAINS - 1);
    return distribution(generator);
}

int get_random_bookings() {
    thread_local std::mt19937 generator(std::random_device{}() + std::hash<std::thread::id>{}(std::this_thread::get_id()));
    std::uniform_int_distribution<int> distribution(BOOK_MIN, BOOK_MAX);
    return distribution(generator);
}

void print_query(int thread_num, int type, int train_num, const string& action) {
    lock_guard<std::mutex> lock(print_mutex);
    cout << "Thread " << thread_num << ": " << action;
    if (type == 1) cout << " Inquiry";
    else if (type == 2) cout << " Booking";
    else if (type == 3) cout << " Cancellation";
    cout << " on Train " << train_num << endl;
}

// --- WORKER THREAD ---
void worker_thread(int thread_num) {
    auto start = std::chrono::steady_clock::now();
    thread_local std::mt19937 generator(std::random_device{}() + std::hash<std::thread::id>{}(std::this_thread::get_id()));
    std::uniform_int_distribution<int> sleep_dist(50, 500);
    std::uniform_int_distribution<int> type_dist(1, 3);

    while (true) {
        std::this_thread::sleep_for(std::chrono::milliseconds(sleep_dist(generator)));
        int train_num = get_random_train();
        int type = type_dist(generator);

        // Check time limit before starting a new request
        auto now = std::chrono::steady_clock::now();
        auto elapsed_seconds = std::chrono::duration_cast<std::chrono::seconds>(now - start);
        if (elapsed_seconds.count() >= config_duration_sec) {
            break;
        }

        // --- PHASE 1: GLOBAL LOAD CONTROL (Using Condition Variable) ---
        {
            print_query(thread_num, type, train_num, "WAITING for system access.");

            std::unique_lock<std::mutex> load_lock(access_mutex);
            access_cond.wait(load_lock, [&]{
                return active_access_count < MAX_CONCURRENT_ACCESS;
            });

            active_access_count++; // Claim the slot
        }

        print_query(thread_num, type, train_num, "GAINED system access.");

        // --- PHASE 2: LOCAL DATA INTEGRITY (Using Train Mutex) ---
        {
            std::lock_guard<std::mutex> train_lock(train_mutex[train_num]);
            lock_guard<std::mutex> print_lock(print_mutex);

            switch (type) {
                case 1: { // Inquiry (Read)
                    telemetry_total_inquiries++;
                    cout << "Thread " << thread_num << ": Train " << train_num
                         << " has " << available_seats[train_num] << " seats available." << endl;
                    break;
                }
                case 2: { // Booking (Write)
                    telemetry_total_bookings++;
                    int num_to_book = get_random_bookings();
                    if (available_seats[train_num] >= num_to_book) {
                        available_seats[train_num] -= num_to_book;
                        telemetry_successful_bookings++;
                        cout << "Thread " << thread_num << ": SUCCESSFULLY BOOKED " << num_to_book
                             << " seats in Train " << train_num << ". Remaining: "
                             << available_seats[train_num] << endl;
                    } else {
                        telemetry_failed_bookings++;
                        cout << "Thread " << thread_num << ": FAILED to book in Train " << train_num << "." << endl;
                    }
                    break;
                }
                case 3: { // Cancellation (Write)
                    telemetry_total_cancellations++;
                    int booked_seats = CAPACITY - available_seats[train_num];
                    if (booked_seats > 0) {
                        std::uniform_int_distribution<int> cancel_dist(1, booked_seats);
                        int num_to_cancel = cancel_dist(generator);
                        available_seats[train_num] += num_to_cancel;
                        telemetry_successful_cancellations++;
                        cout << "Thread " << thread_num << ": SUCCESSFULLY CANCELLED " << num_to_cancel
                             << " seats in Train " << train_num << ". Remaining: "
                             << available_seats[train_num] << endl;
                    } else {
                        telemetry_failed_cancellations++;
                        cout << "Thread " << thread_num << ": Train " << train_num
                             << " has no bookings to cancel." << endl;
                    }
                    break;
                }
            }
        }

        // --- PHASE 3: RELEASE GLOBAL ACCESS (Signaling) ---
        {
            std::lock_guard<std::mutex> release_lock(access_mutex);
            active_access_count--; // Release the slot
        }
        access_cond.notify_one();
    }
}

// --- SYSTEM INVARIANT VERIFICATION ---
void verify_system_state() {
    bool passed = true;
    cout << "\n=========================================\n";
    cout << "      SYSTEM INVARIANT VERIFICATION      \n";
    cout << "=========================================\n";

    // 1. Check seat boundaries
    for (int i = 0; i < MAX_TRAINS; i++) {
        int seats = available_seats[i];
        if (seats < 0 || seats > CAPACITY) {
            cout << "[FAIL] Train " << i << " has invalid seat count: " << seats << endl;
            passed = false;
        }
    }

    // 2. Check active access count
    if (active_access_count != 0) {
        cout << "[FAIL] Active access count is non-zero: " << active_access_count << endl;
        passed = false;
    }

    if (passed) {
        cout << "[PASS] All safety invariants verified successfully.\n";
    } else {
        cout << "[FAIL] Safety invariant violations detected!\n";
    }
    cout << "=========================================\n";
}

// --- MAIN FUNCTION ---
int main(int argc, char* argv[]) {
    // Parse runtime configuration arguments
    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if (arg == "--threads" && i + 1 < argc) {
            config_threads = std::atoi(argv[++i]);
            if (config_threads <= 0 || config_threads > MAX_THREADS) {
                config_threads = MAX_THREADS;
            }
        } else if (arg == "--duration" && i + 1 < argc) {
            config_duration_sec = std::atoi(argv[++i]);
            if (config_duration_sec <= 0) {
                config_duration_sec = DEFAULT_TIME_SEC;
            }
        }
    }

    cout << "Starting Train Reservation Simulation...\n";
    cout << "Configuration: Threads = " << config_threads
         << ", Duration = " << config_duration_sec << " seconds.\n\n";

    for (int i = 0; i < MAX_TRAINS; i++) {
        available_seats[i] = CAPACITY;
    }

    // Creating and running the worker threads
    for (int i = 0; i < config_threads; i++) {
        threads[i] = std::thread(worker_thread, i);
        num_threads++;
    }

    // Wait for all threads to finish
    for (int i = 0; i < num_threads; i++) {
        threads[i].join();
    }

    cout << "\n--- Final Reservation Chart ---\n";
    cout << "    Train number    Available Seats\n";
    for(int i = 0; i < MAX_TRAINS; i++){
        cout << "        " << i << "                " << available_seats[i] << endl;
    }
    
    // Telemetry report
    cout << "\n=========================================\n";
    cout << "            TELEMETRY REPORT             \n";
    cout << "=========================================\n";
    cout << " Total Inquiries: " << telemetry_total_inquiries.load() << "\n";
    cout << " Total Bookings Attempted: " << telemetry_total_bookings.load() << "\n";
    cout << "   - Successful Bookings: " << telemetry_successful_bookings.load() << "\n";
    cout << "   - Failed Bookings: " << telemetry_failed_bookings.load() << "\n";
    cout << " Total Cancellations Attempted: " << telemetry_total_cancellations.load() << "\n";
    cout << "   - Successful Cancellations: " << telemetry_successful_cancellations.load() << "\n";
    cout << "   - Failed Cancellations: " << telemetry_failed_cancellations.load() << "\n";
    cout << "=========================================\n";

    // Run system invariant verification
    verify_system_state();

    cout << "Thanks for using our services!!!\n";
    return 0;
}
