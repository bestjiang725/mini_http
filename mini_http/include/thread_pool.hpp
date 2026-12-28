#ifndef THREAD_POOL_HPP
#define THREAD_POOL_HPP

#include<condition_variable>
#include<cstddef>
#include<functional>
#include<mutex>
#include<queue>
#include<vector>
#include<thread>

class Thread_Pool{
public:
    explicit Thread_Pool(std::size_t thread_count);
    Thread_Pool(const Thread_Pool&)=delete;
    Thread_Pool& operator=(const Thread_Pool&)=delete;
    ~Thread_Pool();

    bool submit(std::function<void()> task);
    void stop();

private:
    void worker_loop();

    std::vector<std::thread>workers_;
    std::queue<std::function<void()>>tasks_;
    std::mutex mutex_;
    std::condition_variable cv_;
    bool stopping=false;

};

#endif