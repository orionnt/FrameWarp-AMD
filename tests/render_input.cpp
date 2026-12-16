#include "../src/render_input.h"
#include <cassert>
#include <cstdio>
int main()
{
	struct Report { int64_t sum_x, sum_y; uint64_t us; } ring[8]{};
	ring[7] = {100, 200, 99000};
	ring[0] = {103, 198, 101000};
	ring[1] = {107, 196, 103000};
	auto read = [&](uint64_t took, uint64_t last, uint64_t now = 104000, uint64_t delay = 0) {
		return render_input::pending(ring, took, last, now, delay, 0.001, -0.001);
	};
	auto a = read(7,9);
	assert(a.yaw == 0.007 && a.pitch == 0.004);
	assert(read(7,9,104000,2000).yaw == 0.003);
	assert(read(7,9,102000).yaw == 0.003);
	assert(read(8,9).yaw == 0.004 && read(9,9).yaw == 0);
	assert(!read(0,9).yaw && !read(9,8).yaw && !read(7,14).yaw);
	assert(!read(7,9,200000).yaw && !read(7,9,104000,4000).yaw);
	assert(!render_input::pending(ring,7,9,104000,0,0,-0.001).yaw);
	ring[1] = {400, -200, 103000};
	a = read(7,9);
	assert(std::abs(a.yaw - 0.12) < 1e-9 && std::abs(a.pitch - 0.16) < 1e-9);
	puts("Render camera input passed");
}
