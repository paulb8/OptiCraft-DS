#pragma once

// Game side of the bottom screen (BottomScreenHud.h): turns item stacks and an
// open container screen into what that file draws.

#include <cstddef>
#include <string>

class Container;
class ItemStack;
class Minecraft;
class Slot;
struct DsiHudSlot;

// What a container screen shows besides its slots, in the screen's own
// coordinates (those its slots use). A screen adds its own in
// GuiContainer::dsiBottomScreenExtras().
struct DsiContainerExtras
{
	struct Label
	{
		const std::string *text;
		int x, y;
	};
	struct Gauge
	{
		int kind; // DsiContainerGauge::kind
		int x, y, filled;
	};
	struct Button
	{
		char text[19];
		int x, y, w, h;
		bool enabled;
	};
	Label labels[2];
	int labelCount = 0;
	Gauge gauges[2];
	int gaugeCount = 0;
	Button buttons[3];
	int buttonCount = 0;

	// `text` has to outlive the call that describes the screen.
	void label(const std::string &text, int x, int y)
	{
		if (labelCount < 2)
			labels[labelCount++] = {&text, x, y};
	}
	void gauge(int kind, int x, int y, int filled)
	{
		if (gaugeCount < 2)
			gauges[gaugeCount++] = {kind, x, y, filled};
	}
	// Touching it calls the screen's dsiBottomScreenButton() with its number,
	// counted in the order they are added. It may lie beside the panel.
	void button(const char *text, int x, int y, int w, int h, bool enabled)
	{
		if (buttonCount == 3)
			return;
		Button &added = buttons[buttonCount++];
		int length = 0;
		for (; text[length] && length < 18; ++length)
			added.text[length] = text[length];
		added.text[length] = 0;
		added.x = x;
		added.y = y;
		added.w = w;
		added.h = h;
		added.enabled = enabled;
	}
};

// How `stack` is drawn: which tiles, tints, count and durability bar. `slot`
// must be zeroed; it is left empty for no stack.
void dsiDescribeStack(ItemStack *stack, DsiHudSlot &slot);

// The stack's name as ASCII, empty for no stack.
void dsiCopyStackName(ItemStack *stack, char *out, std::size_t size);

// Puts the container on the bottom screen for this frame. `selected` is the
// slot the D-pad cursor is on, if any.
void dsiShowContainerOnBottomScreen(Minecraft *mc, Container *container, int xSize, int ySize, Slot *selected,
	const DsiContainerExtras &extras);
