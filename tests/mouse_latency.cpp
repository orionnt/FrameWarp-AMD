#include <cassert>
#include <cstdio>
#include "../src/mouse_latency.h"
int main()
{
	struct Report { int sum_x, sum_y; uint64_t us; } a[16]{};
	MouseLatency m;
	a[15] = {0,0,1000};
	a[0] = {1,0,2000};
	a[1] = {1,0,3000};
	a[2] = {1,2,5000};
	m.observe(a,18,15,6000,true);
	m.observe(a,18,18,8000,true);
	assert(m.count==2 && m.total==9000 && m.pictures==1);
	assert(m.percentile(50)==3 && m.percentile(95)==6);
	m.observe(a,18,18,9000,true);
	m.observe(a,18,16,9000,true);
	assert(m.count==2);
	a[3] = {2,2,10000};
	m.observe(a,19,19,12000,false);
	m.observe(a,19,19,13000,true);
	assert(m.count==2 && m.missed==1);
	m.observe(a,40,40,16000,true);
	assert(m.count==2 && m.missed==2);
	puts("Mouse movement timing tests passed");
}
