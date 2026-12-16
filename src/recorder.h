#pragma once
// Runs of the game's frames with all the warp is given and gives, kept as they are, so that it can be run and judged on real
// frames outside the game. Only with framewarp-capture.on beside the add-on.
// One big buffer the card copies into, made and written out by threads of their own: nothing here waits on the thread that
// shows the pictures. Each run is a folder: data.bin (the buffer as it is) and index.txt, a line for each thing in it:
//   T <frame> <picture> <name> <format> <width> <height> <offset> <row pitch>     a texture
//   B <frame> <picture> <name> <offset> <bytes>                                   bytes of a buffer
//   N <frame> <picture> <name> <numbers...>                                       numbers
#include <d3d12.h>
#include <wrl/client.h>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <string>
#include <thread>

class Recorder
{
public:
	enum State { None, Making, Ready, Recording, Sent, Writing, Failed };
	State state() const { return state_.load(std::memory_order_acquire); }
	// (From any thread that may not wait.) `folder` ends in a backslash.
	void prepare(ID3D12Device *device, const std::wstring &folder, uint64_t bytes)
	{
		State none = None;
		if (!state_.compare_exchange_strong(none, Making))
			return;
		device_ = device;
		folder_ = folder;
		size_ = bytes;
		std::thread([this] {
			SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
			CreateDirectoryW(folder_.c_str(), nullptr);
			D3D12_HEAP_PROPERTIES heap = {};
			heap.Type = D3D12_HEAP_TYPE_READBACK;
			D3D12_RESOURCE_DESC desc = {};
			desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			desc.Width = size_;
			desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
			desc.SampleDesc.Count = 1;
			desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
			const bool made = SUCCEEDED(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&buffer_))) &&
				SUCCEEDED(buffer_->Map(0, nullptr, &map_)) && map_ != nullptr;
			state_.store(made ? Ready : Failed, std::memory_order_release);
		}).detach();
	}
	bool begin(const char *what)
	{
		if (state() != Ready)
			return false;
		used_ = 0;
		full_ = false;
		index_.clear();
		index_.reserve(1 << 18);
		line("# %s\n", what);
		state_.store(Recording, std::memory_order_release);
		return true;
	}
	bool full() const { return full_; }
	// (`state`: as the texture is, and is left.)
	bool texture(ID3D12GraphicsCommandList *list, uint32_t frame, uint32_t picture, const char *name, ID3D12Resource *from, D3D12_RESOURCE_STATES is)
	{
		if (state() != Recording || from == nullptr)
			return false;
		const D3D12_RESOURCE_DESC desc = from->GetDesc();
		D3D12_PLACED_SUBRESOURCE_FOOTPRINT print = {};
		uint64_t bytes = 0;
		device_->GetCopyableFootprints(&desc, 0, 1, 0, &print, nullptr, nullptr, &bytes);
		const uint64_t at = (used_ + 511) & ~511ull;
		if (bytes == UINT64_MAX || at + bytes > size_)
		{
			full_ = true;
			return false;
		}
		print.Offset = at;
		D3D12_RESOURCE_BARRIER barrier = {};
		barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
		barrier.Transition.pResource = from;
		barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
		barrier.Transition.StateBefore = is;
		barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
		list->ResourceBarrier(1, &barrier);
		D3D12_TEXTURE_COPY_LOCATION source = {}, target = {};
		source.pResource = from;
		source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
		target.pResource = buffer_.Get();
		target.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
		target.PlacedFootprint = print;
		list->CopyTextureRegion(&target, 0, 0, 0, &source, nullptr);
		barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
		barrier.Transition.StateAfter = is;
		list->ResourceBarrier(1, &barrier);
		line("T %u %u %s %u %llu %u %llu %u\n", frame, picture, name, static_cast<uint32_t>(print.Footprint.Format), static_cast<unsigned long long>(desc.Width), desc.Height,
			static_cast<unsigned long long>(at), print.Footprint.RowPitch);
		used_ = at + bytes;
		return true;
	}
	// (Of an upload buffer: it can be copied from as it is.)
	bool bytes(ID3D12GraphicsCommandList *list, uint32_t frame, uint32_t picture, const char *name, ID3D12Resource *from, uint32_t count)
	{
		const uint64_t at = (used_ + 511) & ~511ull;
		if (state() != Recording || from == nullptr || at + count > size_)
			return false;
		list->CopyBufferRegion(buffer_.Get(), at, from, 0, count);
		line("B %u %u %s %llu %u\n", frame, picture, name, static_cast<unsigned long long>(at), count);
		used_ = at + count;
		return true;
	}
	template <typename T> void numbers(uint32_t frame, uint32_t picture, const char *name, const T *values, int count)
	{
		if (state() != Recording)
			return;
		line("N %u %u %s", frame, picture, name);
		for (int i = 0; i < count; i++)
			line(" %.17g", static_cast<double>(values[i]));
		line("\n");
	}
	// The run is whole; the card will have done all of it when its fence says `value`.
	void sent(uint64_t value)
	{
		if (state() != Recording)
			return;
		until_ = value;
		state_.store(Sent, std::memory_order_release);
	}
	// (At each present.) True once, when the card has done a run and it is being written.
	bool look(uint64_t completed)
	{
		if (state() != Sent || completed < until_)
			return false;
		state_.store(Writing, std::memory_order_release);
		const int number = runs_++;
		std::thread([this, number] {
			SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
			wchar_t name[16];
			swprintf(name, 16, L"%02d", number);
			const std::wstring at = folder_ + name;
			CreateDirectoryW(at.c_str(), nullptr);
			bool good = false;
			const HANDLE file = CreateFileW((at + L"\\data.bin").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (file != INVALID_HANDLE_VALUE)
			{
				good = true;
				for (uint64_t off = 0; off < used_ && good; off += 8 << 20)
				{
					const DWORD count = static_cast<DWORD>(used_ - off < (8 << 20) ? used_ - off : (8 << 20));
					DWORD wrote = 0;
					good = WriteFile(file, static_cast<const uint8_t *>(map_) + off, count, &wrote, nullptr) && wrote == count;
				}
				CloseHandle(file);
			}
			// (Last: a run without it is not whole.)
			if (FILE *const text = good ? _wfopen((at + L"\\index.txt").c_str(), L"wb") : nullptr)
			{
				fwrite(index_.data(), 1, index_.size(), text);
				fclose(text);
				written_++;
			}
			state_.store(Ready, std::memory_order_release);
		}).detach();
		return true;
	}
	int written() const { return written_.load(); }
	int runs() const { return runs_; }

private:
	void line(const char *format, ...)
	{
		char text[512];
		va_list list;
		va_start(list, format);
		vsnprintf(text, sizeof(text), format, list);
		va_end(list);
		index_ += text;
	}
	std::atomic<State> state_{None};
	Microsoft::WRL::ComPtr<ID3D12Device> device_;
	Microsoft::WRL::ComPtr<ID3D12Resource> buffer_;
	void *map_ = nullptr;
	std::wstring folder_;
	std::string index_;
	uint64_t size_ = 0, used_ = 0, until_ = 0;
	bool full_ = false;
	int runs_ = 0;
	std::atomic<int> written_{0};
};

// How long the card is at work between two places in somebody else's list (frame generation's, recorded by AMD's library).
class CardTimer
{
public:
	static constexpr uint32_t RING = 16;
	bool make(ID3D12Device *device)
	{
		D3D12_QUERY_HEAP_DESC heap = {D3D12_QUERY_HEAP_TYPE_TIMESTAMP, RING * 2, 0};
		D3D12_HEAP_PROPERTIES where = {};
		where.Type = D3D12_HEAP_TYPE_READBACK;
		D3D12_RESOURCE_DESC desc = {};
		desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		desc.Width = RING * 16;
		desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
		desc.SampleDesc.Count = 1;
		desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		void *map = nullptr;
		if (FAILED(device->CreateQueryHeap(&heap, IID_PPV_ARGS(&heap_))) ||
			FAILED(device->CreateCommittedResource(&where, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&back_))) ||
			FAILED(back_->Map(0, nullptr, &map)))
			return false;
		map_ = static_cast<uint64_t *>(map);
		return true;
	}
	void before(ID3D12GraphicsCommandList *list)
	{
		if (map_ == nullptr)
			return;
		// (Sixteen runs ago: long done.)
		const uint64_t *const t = map_ + (runs_ % RING) * 2;
		if (runs_ >= RING && t[1] > t[0] && t[1] - t[0] < 100000000)
		{
			ticks_ += t[1] - t[0];
			count_++;
		}
		list->EndQuery(heap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, (runs_ % RING) * 2);
	}
	void after(ID3D12GraphicsCommandList *list)
	{
		if (map_ == nullptr)
			return;
		const uint32_t at = (runs_ % RING) * 2;
		list->EndQuery(heap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, at + 1);
		list->ResolveQueryData(heap_.Get(), D3D12_QUERY_TYPE_TIMESTAMP, at, 2, back_.Get(), at * 8ull);
		runs_++;
	}
	// (Ticks and runs since it was asked last.)
	void take(uint64_t &ticks, uint64_t &count)
	{
		ticks = ticks_.exchange(0);
		count = count_.exchange(0);
	}

private:
	Microsoft::WRL::ComPtr<ID3D12QueryHeap> heap_;
	Microsoft::WRL::ComPtr<ID3D12Resource> back_;
	uint64_t *map_ = nullptr;
	uint32_t runs_ = 0;
	std::atomic<uint64_t> ticks_{0}, count_{0};
};
