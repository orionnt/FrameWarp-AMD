#pragma once
// How much of what the look code turns the game's camera really turns. On foot it is all of it; behind a car the game
// takes 0.6 of it (seen on 2026-12-13: 1.6667 times too much was foretold at every frame rate, and each picture was
// swung that much too far and back). It is measured for each kind of camera, from the camera's own turn.
// (Only a plain difference counts. On foot a kick, the sway of a gun and the end of a zoom gave 0.97 to 1.06 from one
// moment to the next, thirty times in twenty seconds, and the drawing ahead swung with it.)
#include <algorithm>
#include <cmath>

namespace look_gain
{
constexpr int MODES = 4, KEEP = 9;
class Gain
{
public:
	double of(int mode, int axis) const { return gain_[mode & 3][axis]; }
	// What the look code turned (`told`) and what the camera did, radians. True: the gain is another from now on.
	bool saw(int mode, int axis, double told, double did)
	{
		if (std::fabs(told) < 0.0025)
			return false;
		const double ratio = did / told;
		if (!(ratio > 0.1 && ratio < 3.0))
			return false;
		Axis &a = seen_[mode & 3][axis];
		a.last[a.count++ % KEEP] = ratio;
		if (a.count < KEEP)
			return false;
		double order[KEEP];
		std::copy(a.last, a.last + KEEP, order);
		std::sort(order, order + KEEP);
		const double middle = order[KEEP / 2];
		// (Only where they agree: the view stopped at its highest, a kick or a sway is not a gain. A small correction has
		// to be told by nearly all of them, to a hair; and on foot there is none to make.)
		int agree = 0, to_a_hair = 0;
		for (const double one : order)
		{
			agree += std::fabs(one - middle) < 0.015 * middle ? 1 : 0;
			to_a_hair += std::fabs(one - middle) < 0.004 * middle ? 1 : 0;
		}
		const double by = std::fabs(middle - gain_[mode & 3][axis]) / gain_[mode & 3][axis];
		if (!(by > 0.08 && agree >= 7) && !(by > 0.01 && to_a_hair >= 8 && (mode & 3) != 0))
			return false;
		gain_[mode & 3][axis] = middle;
		return true;
	}

private:
	struct Axis
	{
		double last[KEEP] = {};
		unsigned count = 0;
	};
	Axis seen_[MODES][2];
	// (First person, third person, driving, between two: see camera_profiles.h.)
	double gain_[MODES][2] = {{1, 1}, {1, 1}, {0.6, 0.6}, {1, 1}};
};
}
