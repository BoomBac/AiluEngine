#pragma once

#include <thread>
#include "Framework/Common/ThreadName.h"
#ifndef __THREAD_POOL_H__
#define __THREAD_POOL_H__

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <future>
#include <mutex>
#include <queue>
#include <Windows.h>
#include <objbase.h>
#include <format>
#include <utility>

#include "TimeMgr.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Common/NonCopyable.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/Containers/List.h"
#include "Framework/Common/Log.h"
#include "Container.hpp"
#include "generated/ThreadPool.gen.h"

using std::unique_lock;
using std::packaged_task;
using std::mutex;
using std::bind;
using std::forward;
using std::make_shared;

namespace Ailu
{
	namespace Core
	{
		AENUM()
		enum class EThreadStatus
		{
			kNotStarted,
			kRunning,
			kIdle
		};
		class AILU_API ThreadPool : public NonCopyable
		{
		public:
			static void Init(u8 thread_num, std::string name = "GlobalThreadPool");
			static void Shutdown();
			static ThreadPool &Get();
            static ThreadPool *TryGet() { return s_instance; }
			struct Task
			{
				String _name;
				std::function<void()> _task;
			};
			explicit ThreadPool(u8 thread_num, std::string name = "ALThreadPool") : _initial_thread_count(thread_num), _pool_name(std::move(name))
			{
				s_instance = this;
				s_total_thread_num += thread_num;
				if (s_total_thread_num > 1.5 * std::thread::hardware_concurrency())
				{
					LOG_WARNING("The number of threads currently running({}) is greater than the hardware recommendation, note the performance tradeoff", s_total_thread_num)
				}
				Start(thread_num);
			}
			explicit ThreadPool(std::string name = "ALThreadPool") : ThreadPool(std::thread::hardware_concurrency(), std::move(name)) {};
			~ThreadPool()
			{
				Release();
				if (s_instance == this)
					s_instance = nullptr;
			}
			u16 ThreadNum() const { return _initial_thread_count; }
			void ClearRecords() 
			{ 
				for (auto &record: _task_time_records)
					record.clear();
			}
			const Vector<EThreadStatus>& StatusView() const{return _thread_status;}
			EThreadStatus Status(u16 thread_id) const
			{
				if (thread_id >= _thread_status.size())
					return EThreadStatus::kNotStarted;
				return _thread_status[thread_id];
			}
			//task_name:work_start_time(since_cur_tick):work_duration
			const Vector<List<std::tuple<String,f32, f32>>> &TaskTimeRecordView() const { return _task_time_records; }
			const List<std::tuple<String, f32, f32>>& TaskTimeRecord(u16 thread_id) const
			{
	
				if (thread_id >= _task_time_records.size())
					return _task_time_records[0];
				return _task_time_records[thread_id];
			}
			template<typename Callable, typename... Args>
			auto Enqueue(const String& name,Callable &&task, Args &&...args) -> std::future<std::invoke_result_t<Callable, Args...>>
			{
				if (_b_stopping.load())
					throw std::runtime_error(std::format("Thread pool: {0} already been released!!", _pool_name));
				using return_type = typename std::invoke_result_t<Callable, Args...>;
				auto wrapper = make_shared<packaged_task<return_type()>>(bind(forward<Callable>(task), std::forward<Args>(args)...));
				std::future<return_type> ret = wrapper->get_future();
				auto new_task = Task{name, [=](){ (*wrapper)(); }};
				while(!_tasks.Push(new_task))
					std::this_thread::yield();
				_task_cv.notify_one();
				return ret;
			}
			template<typename Callable, typename...Args>
			auto Enqueue(Callable&& task, Args&&... args) -> std::future<std::invoke_result_t<Callable, Args...>>
			{
				return Enqueue("no_name_task", std::forward<Callable>(task), std::forward<Args>(args)...);
			}
			void Release()
			{
				Stop();
				_threads.clear();
				_thread_status.clear();
				_task_time_records.clear();
				s_total_thread_num -= _initial_thread_count;
				_initial_thread_count = 0;
			}
		private:
			void Start(size_t num_threads)
			{
				//LOG_INFO("Thread pool {} is starting...", _pool_name);
				_thread_status.resize(num_threads, EThreadStatus::kNotStarted);
				_task_time_records.resize(num_threads);
				for (auto i = 0u; i < num_threads; ++i)
				{
					std::string thread_name = std::format("Worker_{0}", _s_global_thread_id++);
					_threads.emplace_back([=, this]() {
						SetThreadName(thread_name);
                        const HRESULT com_result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                        if (FAILED(com_result) && com_result != RPC_E_CHANGED_MODE)
                            LOG_WARNING("ThreadPool worker COM initialization failed (HRESULT=0x{:08x})", static_cast<u32>(com_result));
						while (true)
						{
							if (auto task = _tasks.Pop(); task.has_value() == true)
							{
								_thread_status[i] = EThreadStatus::kRunning;
								task.value()._task();
								_thread_status[i] = EThreadStatus::kIdle;
							}
							else
							{
								std::unique_lock<std::mutex> lock(_wake_mutex);
								_task_cv.wait(lock, [this] { return _b_stopping.load() || !_tasks.Empty(); });
								if (_b_stopping.load() && _tasks.Empty()) {
									break;
								}
							}
						}
                        if (SUCCEEDED(com_result))
                            CoUninitialize();
						});
				}
			}
			void Stop() noexcept
			{
				_b_stopping.store(true);
				_task_cv.notify_all();
				for (auto& t : _threads)
				{
					if (t.joinable())
						t.join();
				}
			}
		private:
			u8 _initial_thread_count = 0;
			inline static u8 _s_global_thread_id = 0u;
			inline static u8 s_total_thread_num = 0u;
			List<std::thread> _threads;
			std::condition_variable _task_cv;
			std::mutex _wake_mutex;
			std::atomic<bool> _b_stopping;
			LockFreeQueue<Task,256> _tasks;
			Vector<EThreadStatus> _thread_status;
			std::string _pool_name;
			inline static ThreadPool *s_instance = nullptr;
			Vector<List<std::tuple<String,f32,f32>>> _task_time_records;
		};
	}
}


#endif // !THREAD_POOL_H__
