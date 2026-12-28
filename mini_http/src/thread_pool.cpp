#include"thread_pool.hpp"
#include<exception>
#include<iostream>
#include<utility>

Thread_Pool::Thread_Pool(std:: size_t count){
    for(std::size_t i=0;i<count;++i){
        workers_.emplace_back([this]() {worker_loop();});
    }
}

Thread_Pool::~Thread_Pool(){
    stop();
}

bool Thread_Pool::submit(std::function<void()> task){
    {
        std::lock_guard<std::mutex>lock(mutex_);
        if(stopping){
            return false;
        }
        tasks_.push(std::move(task));
    }
    cv_.notify_one();//通知
    return true;

}

void Thread_Pool:: stop(){
    {
        std::lock_guard<std::mutex>lock(mutex_);
        stopping=true;
    }
    cv_.notify_all();
    for(auto& it:workers_){
        if(it.joinable()){
            it.join();
        }
    }
    workers_.clear();
}

void Thread_Pool::worker_loop(){

    for(;;){
        std::function<void()> task;
    {
        std::unique_lock<std::mutex> lock(mutex_);
        cv_.wait(lock,[this](){
            return stopping|| !tasks_.empty();
        }
        );
        if(stopping&&tasks_.empty()){
            return;
        }

        task=std::move(tasks_.front());
        tasks_.pop();
    }

    try{
        task();
    }
    catch(const std::exception& e){
        std::cerr<<"woker exception: "<<e.what()<<"\n";
    }
    catch(...){
        std::cerr<<"Unknow\n";

    }
    }

}

