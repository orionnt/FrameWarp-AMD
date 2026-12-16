#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstddef>

namespace render_input
{
struct Turn { double yaw, pitch; uint64_t report; };

// Reports contain inclusive, cumulative counts. The game will process these
// reports normally later. Each render starts from the game's own pose.
template<class Report, size_t N>
Turn pending(const Report (&ring)[N], uint64_t took, uint64_t newest,
	uint64_t now, uint64_t delay, double horizontal, double vertical)
{
	if (!took || newest <= took || newest - took >= N - 2 || delay > now)
		return {};
	const uint64_t cutoff = now - delay;
	while (newest > took && ring[newest % N].us > cutoff)
		--newest;
	if (newest == took || now - ring[(took + 1) % N].us >= 80000)
		return {};
	const auto &base = ring[took % N], &end = ring[newest % N];
	const double x = horizontal * double(end.sum_x - base.sum_x);
	const double y = vertical * double(end.sum_y - base.sum_y);
	// Cap bursts without changing direction.
	const double scale = 0.20 / std::max(0.20, std::hypot(x, y));
	return {scale * x, scale * y, newest};
}
}
