#pragma once
#include "engine/point.hpp"

namespace devilution {
// No items are removed while dragging: an outside release is a safe cancel.
struct CtrBeltGesture {
	int slot = -1;
	Point origin {};
	bool dragging = false;
	void Begin(int value, Point point) {
		slot = value; origin = point; dragging = false;
	}
	void Update(Point point) {
		if (slot < 0) return;
		const int dx = point.x - origin.x, dy = point.y - origin.y;
		if (dx * dx + dy * dy >= 100) dragging = true;
	}
	void Cancel() { slot = -1; }
};
}
