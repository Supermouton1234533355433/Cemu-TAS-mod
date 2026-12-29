#pragma once

#if BOOST_OS_WINDOWS

#endif

class Fiber
{
public:
	Fiber(void(*FiberEntryPoint)(void* userParam), void* userParam, void* privateData);
	~Fiber();

	static Fiber* PrepareCurrentThread(void* privateData = nullptr);
	static void Switch(Fiber& targetFiber);
	static void* GetFiberPrivateData();

	// savestates (Windows build). Only for fibers which are not currently running
	static Fiber* Current();
	void SaveStack(std::vector<uint8>& stack, void*& context) const;
	void LoadStack(const std::vector<uint8>& stack, void* context);
private:
	Fiber(void* privateData); // fiber from current thread

	void* m_implData{nullptr};
	void* m_privateData;
	void* m_stackPtr{ nullptr };
	// Windows build: needed to start the fiber the first time it is switched to
	void(*m_entryPoint)(void*){nullptr};
	void* m_userParam{nullptr};
	friend struct FiberStart;
};