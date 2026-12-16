#pragma once
#include <cstdint>
#include <algorithm>

// One cursor per endpoint. Count each movement once, including every report
// inside a batched frame. A click, an idle report or a repeated frame adds
// no latency sample. Only the fence observer owns these counters.
struct MouseLatency
{
	uint64_t last = 0, total = 0, count = 0, missed = 0, pictures = 0;
	uint32_t bins[2001]{}; // quarter milliseconds through 500 ms

	template<class Report, size_t N>
	void observe(const Report (&ring)[N], uint64_t newest, uint64_t used, uint64_t done, bool timed)
	{
		if (!used || used <= last || used > newest) return;
		const auto from = last;
		last = used;
		if (!from || newest - from >= N - 2 || used - from > 4096)
		{
			if (from) ++missed;
			return;
		}
		const auto before = count;
		for (uint64_t i = from + 1; i <= used; ++i)
		{
			const auto &a = ring[(i - 1) % N], &b = ring[i % N];
			if (a.sum_x == b.sum_x && a.sum_y == b.sum_y) continue;
			if (!timed || b.us > done || done - b.us > 500000) { ++missed; continue; }
			const auto elapsed = done - b.us;
			total += elapsed;
			++bins[(elapsed + 125) / 250];
			++count;
		}
		pictures += count > before;
	}
	double percentile(int p) const
	{
		uint64_t n = 0;
		for (int i = 0; i <= 2000; ++i)
			if ((n += bins[i]) * 100 >= count * p) return i * 0.25;
		return 0;
	}
};
