#include "Fiber.h"
#include <Windows.h>
#include <boost/context/detail/fcontext.hpp>

// Fibers on stacks allocated by Cemu (instead of CreateFiber), so that they can be copied for savestates.
// For a suspended fiber, m_implData holds its saved context, which lives on its own stack

namespace ctx = boost::context::detail;

static constexpr size_t kStackSize = 2 * 1024 * 1024;
static constexpr size_t kGuardSize = 64 * 1024; // no access, so that an overflow crashes instead of corrupting memory

thread_local Fiber* sCurrentFiber{};

struct FiberStart
{
	// the context handed over by a switch belongs to the fiber we came from
	static void Arrived(const ctx::transfer_t& transfer)
	{
		((Fiber*)transfer.data)->m_implData = transfer.fctx;
	}

	static void Run(ctx::transfer_t transfer)
	{
		Arrived(transfer);
		Fiber* self = sCurrentFiber;
		self->m_entryPoint(self->m_userParam);
		cemu_assert(false); // Cemu's fibers switch away and never return
	}
};

Fiber::Fiber(void(*FiberEntryPoint)(void* userParam), void* userParam, void* privateData) : m_privateData(privateData), m_entryPoint(FiberEntryPoint), m_userParam(userParam)
{
	uint8* stack = (uint8*)VirtualAlloc(nullptr, kGuardSize + kStackSize, MEM_RESERVE, PAGE_NOACCESS);
	cemu_assert(stack != nullptr);
	cemu_assert(VirtualAlloc(stack + kGuardSize, kStackSize, MEM_COMMIT, PAGE_READWRITE) != nullptr);
	m_stackPtr = stack;
	m_implData = ctx::make_fcontext(stack + kGuardSize + kStackSize, kStackSize, &FiberStart::Run);
}

Fiber::Fiber(void* privateData) : m_privateData(privateData)
{
	// the calling thread keeps its own stack, its context is saved by the first switch away from it
}

Fiber::~Fiber()
{
	if (m_stackPtr)
		VirtualFree(m_stackPtr, 0, MEM_RELEASE);
}

Fiber* Fiber::PrepareCurrentThread(void* privateData)
{
	cemu_assert_debug(sCurrentFiber == nullptr); // thread already prepared
	Fiber* currentFiber = new Fiber(privateData);
	sCurrentFiber = currentFiber;
	return currentFiber;
}

void Fiber::Switch(Fiber& targetFiber)
{
	Fiber* from = sCurrentFiber;
	if (from == &targetFiber)
		return;
	sCurrentFiber = &targetFiber;
	const ctx::transfer_t transfer = ctx::jump_fcontext(targetFiber.m_implData, from);
	// someone switched back to us
	FiberStart::Arrived(transfer);
}

void* Fiber::GetFiberPrivateData()
{
	return sCurrentFiber->m_privateData;
}

Fiber* Fiber::Current()
{
	return sCurrentFiber;
}

void Fiber::SaveStack(std::vector<uint8>& stack, void*& context) const
{
	// a suspended fiber only uses the part above its saved context
	const uint8* top = (const uint8*)m_stackPtr + kGuardSize + kStackSize;
	context = m_implData;
	stack.assign((const uint8*)m_implData, top);
}

void Fiber::LoadStack(const std::vector<uint8>& stack, void* context)
{
	m_implData = context;
	memcpy(context, stack.data(), stack.size());
}
