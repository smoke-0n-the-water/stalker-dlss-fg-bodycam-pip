#include "stdafx.h"
#include "AIAsyncPrepare.h"

namespace AIAsyncPrepare
{
Task::Task() : m_function(nullptr), m_context(nullptr), m_status(static_cast<u8>(TaskStatus::Idle))
{}

Task::~Task()
{
	wait();
}

bool Task::submit(prepare_function function, void* context)
{
	if (!function || !context || status() != TaskStatus::Idle || !m_group.empty())
		return false;

	m_function = function;
	m_context = context;
	m_status.store(static_cast<u8>(TaskStatus::Running), std::memory_order_release);

	// Prepare work is speculative and has a scheduler-sized window before commit.
	// Keep it below frame-critical high-priority lanes so render/audio/simulation
	// jobs can overtake queued AI precompute without waiting behind it.
	if (xr_jobs::submit(&Task::worker_entry, this, &m_group, xr_jobs::priority::normal))
		return true;

	m_status.store(static_cast<u8>(TaskStatus::Idle), std::memory_order_release);
	m_function = nullptr;
	m_context = nullptr;
	return false;
}

TaskStatus Task::status() const
{
	return static_cast<TaskStatus>(m_status.load(std::memory_order_acquire));
}

bool Task::ready() const
{
	return status() == TaskStatus::Ready && m_group.empty();
}

bool Task::retire_ready()
{
	if (!ready())
		return false;

	m_function = nullptr;
	m_context = nullptr;
	m_status.store(static_cast<u8>(TaskStatus::Idle), std::memory_order_release);
	return true;
}

void Task::wait()
{
	xr_jobs::wait(m_group);
	if (status() == TaskStatus::Ready)
		retire_ready();
}

void Task::worker_entry(void* context)
{
	Task& task = *static_cast<Task*>(context);

	prepare_function function = task.m_function;
	void* function_context = task.m_context;
	if (function && function_context)
		function(function_context);

	// Release publishes every result write before the main-thread Ready poll.
	task.m_status.store(static_cast<u8>(TaskStatus::Ready), std::memory_order_release);
}
} // namespace AIAsyncPrepare
