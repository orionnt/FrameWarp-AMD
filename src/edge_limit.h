#pragma once
// How far past everything that was drawn the view may be turned, under frame generation. In a hard flick the mouse is
// further on than any frame there is, and a third of the screen would have to be made up. So past the cameras that were
// drawn (`low` to `high`: this picture's and those of the frames just before) the view goes on freely for a little,
// then ever less, and never further than `most`: it trails the mouse for that moment, and catches up as the mouse slows.
// Slow and ordinary turns are not touched. Back over what was drawn already it is free.
#include <algorithm>
#include <cmath>

namespace edge
{
inline double soft(double past, double most)
{
	const double free = 0.42 * most;
	return past <= free ? past : free + (most - free) * std::tanh((past - free) / (most - free));
}
// `most` 0: no limit.
inline double limited(double turn, double low, double high, double most)
{
	if (most <= 0)
		return turn;
	if (turn > high)
		return high + soft(turn - high, most);
	if (turn < low)
		return low - soft(low - turn, most);
	return turn;
}
}
