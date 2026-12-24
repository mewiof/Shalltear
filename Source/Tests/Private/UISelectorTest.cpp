#include "TestsPCH.h"

#include "Shalltear/Core/Jobs/JobSystem.h"
#include "Shalltear/Core/Log.h"

#include "UITestUtil.h"

#include <bit>
#include <mutex>
#include <random>

using namespace Shalltear;
using namespace UITest;

namespace {

	UI::ContextDesc Desc() {
		UI::ContextDesc desc;
		desc.sizePx = {400, 300};
		desc.contentScale = 1.0f;
		return desc;
	}

	struct Rig {
		UI::Context ctx{Desc(), nullptr};

		explicit Rig(std::string_view sheet) { ctx.LoadStyleSheet(sheet); }

		UI::ElementHandle Add(UI::ElementHandle parent, std::initializer_list<std::string_view> classes = {}) {
			UI::ElementHandle element = MakeChild(ctx, parent, FixedBox(60.0f, 20.0f));
			for (std::string_view name : classes) {
				ctx.AddClass(element, StringHash(name));
			}
			return element;
		}

		UI::ElementHandle Add(std::initializer_list<std::string_view> classes = {}) { return Add(ctx.GetRoot(), classes); }

		f32 Opacity(UI::ElementHandle element) const { return ctx.GetComputedStyle(element).opacity; }

		void Send(InputEventType type, Vec2 point) {
			InputEvent event{};
			event.type = type;
			event.button = MouseButton::Left;
			event.mousePosPx = {static_cast<i32>(point.x), static_cast<i32>(point.y)};
			ctx.InjectInput(event);
			ctx.Update();
		}

		Vec2 CenterOf(UI::ElementHandle element) {
			ctx.Update();
			const UI::Rect box = ctx.GetLayout(element).borderBox;
			return {box.x + box.w * 0.5f, box.y + box.h * 0.5f};
		}
	};

	class MessageSink : public ILogSink {
	public:
		void ReceiveLog(const LogEvent& event) override {
			std::lock_guard<std::mutex> lock(_mutex);
			_messages.push_back(str(event.message));
		}
		void Flush() override {}

		u32 Count(std::string_view message) const {
			std::lock_guard<std::mutex> lock(_mutex);
			return static_cast<u32>(std::count(_messages.begin(), _messages.end(), message));
		}
	private:
		mutable std::mutex _mutex;
		std::vector<str> _messages;
	};

} // anonymous namespace

TEST(UISelectorTest, CompoundNeedsEachPart) {
	Rig rig(".button { opacity: 0.1; } .button.primary { opacity: 0.2; } .tab.primary { opacity: 0.3; } label#go.primary { opacity: 0.4; }");
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add({"button"})), 0.1f);
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add({"button", "primary"})), 0.2f);
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add({"primary", "button"})), 0.2f);
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add({"tab", "wide", "primary"})), 0.3f);
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add({"wide", "primary", "tall", "button"})), 0.2f);

	UI::ElementHandle go = rig.Add({"primary"});
	EXPECT_FLOAT_EQ(rig.Opacity(go), 1.0f);
	rig.ctx.SetTypeTag(go, "label"_hash);
	EXPECT_FLOAT_EQ(rig.Opacity(go), 1.0f);
	rig.ctx.SetId(go, "go"_hash);
	EXPECT_FLOAT_EQ(rig.Opacity(go), 0.4f);
}

TEST(UISelectorTest, ListStylesEachSelector) {
	Rig rig(".a, .b.c,\n#hud { opacity: 0.5; } .b { opacity: 0.25; }");
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add({"a"})), 0.5f);
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add({"b"})), 0.25f);
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add({"b", "c"})), 0.5f);
	UI::ElementHandle hud = rig.Add({"b"});
	rig.ctx.SetId(hud, "hud"_hash);
	EXPECT_FLOAT_EQ(rig.Opacity(hud), 0.5f);

	UI::StyleSheet sheet;
	sheet.Parse(".a, .b.c, #hud { width: 1px; height: 2px; }");
	ASSERT_EQ(sheet.GetRules().size(), 3u);
	for (const UI::StyleRule& rule : sheet.GetRules()) {
		EXPECT_EQ(rule.properties.size(), 2u);
	}
	EXPECT_EQ(sheet.GetRules()[0].specificity, 10);
	EXPECT_EQ(sheet.GetRules()[1].specificity, 20);
	EXPECT_EQ(sheet.GetRules()[2].specificity, 100);
}

TEST(UISelectorTest, DescendantNeedsItsAncestor) {
	Rig rig(".card .title { opacity: 0.5; }");
	UI::ElementHandle card = rig.Add({"card"});
	EXPECT_FLOAT_EQ(rig.Opacity(card), 1.0f);
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add({"title"})), 1.0f);
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add(card, {"title"})), 0.5f);
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add(rig.Add(card), {"title"})), 0.5f);
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add(rig.Add({"title"}), {"card"})), 1.0f);
}

TEST(UISelectorTest, ChildNeedsItsParent) {
	Rig rig(".card > .title { opacity: 0.5; } .list>*>.leaf { opacity: 0.25; }");
	UI::ElementHandle card = rig.Add({"card"});
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add(card, {"title"})), 0.5f);
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add(rig.Add(card), {"title"})), 1.0f);

	UI::ElementHandle list = rig.Add({"list"});
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add(list, {"leaf"})), 1.0f);
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add(rig.Add(list), {"leaf"})), 0.25f);
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add(rig.Add(rig.Add(list)), {"leaf"})), 1.0f);
}

TEST(UISelectorTest, SearchGoesPastNearMiss) {
	Rig rig(".a > .b .c { opacity: 0.5; } .x .y > .z .w { opacity: 0.25; }");
	UI::ElementHandle nearMiss = rig.Add(rig.Add(rig.Add(rig.Add({"a"}), {"b"})), {"b"});
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add(nearMiss, {"c"})), 0.5f);
	UI::ElementHandle noMatch = rig.Add(rig.Add(rig.Add({"b"})), {"b"});
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add(noMatch, {"c"})), 1.0f);

	UI::ElementHandle chain = rig.Add(rig.Add(rig.Add(rig.Add({"x"}), {"y"}), {"z"}), {"z"});
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add(chain, {"w"})), 0.25f);
	UI::ElementHandle noRoot = rig.Add(rig.Add(rig.Add({"y"}), {"z"}), {"z"});
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add(noRoot, {"w"})), 1.0f);
}

TEST(UISelectorTest, AncestorsInWrittenOrder) {
	UI::StyleSheet sheet;
	sheet.Parse("#a > .b label {}");
	ASSERT_EQ(sheet.GetRules().size(), 1u);
	const UI::StyleRule& rule = sheet.GetRules()[0];
	ASSERT_EQ(rule.ancestors.size(), 2u);
	EXPECT_EQ(rule.ancestors[0].id, "a"_hash);
	EXPECT_TRUE(rule.ancestors[0].isParent);
	EXPECT_EQ(rule.ancestors[1].classes[0], "b"_hash);
	EXPECT_FALSE(rule.ancestors[1].isParent);
	EXPECT_EQ(rule.target.tag, "label"_hash);
	EXPECT_EQ(rule.specificity, 111);
}

TEST(UISelectorTest, SpecificityCountsEachPart) {
	Rig rig(".a .b { opacity: 0.5; } .b { opacity: 0.25; } #top .c { opacity: 0.6; } .c.d.e { opacity: 0.7; } .f.f { opacity: 0.8; } .f { opacity: 0.9; } * > .g { opacity: 0.3; } .g { opacity: 0.4; }");
	UI::ElementHandle a = rig.Add({"a"});
	rig.ctx.SetId(a, "top"_hash);
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add(a, {"b"})), 0.5f);
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add(a, {"c", "d", "e"})), 0.6f);
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add({"c", "d", "e"})), 0.7f);
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add({"f"})), 0.8f);
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add({"g"})), 0.4f);
}

TEST(UISelectorTest, ChainedStatesNeedEachOne) {
	Rig rig(".a:hover { opacity: 0.9; } .b:hover:active { opacity: 0.5; } .c:focus:hover { opacity: 0.25; }");
	UI::ElementHandle a = rig.Add({"a"});
	UI::ElementHandle b = rig.Add({"b"});
	UI::ElementHandle c = rig.Add({"c"});

	rig.Send(InputEventType::MouseMove, rig.CenterOf(a));
	EXPECT_FLOAT_EQ(rig.Opacity(a), 0.9f);
	rig.Send(InputEventType::MouseDown, rig.CenterOf(a));
	EXPECT_FLOAT_EQ(rig.Opacity(a), 1.0f);
	rig.Send(InputEventType::MouseUp, rig.CenterOf(a));

	rig.Send(InputEventType::MouseMove, rig.CenterOf(b));
	EXPECT_FLOAT_EQ(rig.Opacity(b), 1.0f);
	rig.Send(InputEventType::MouseDown, rig.CenterOf(b));
	EXPECT_FLOAT_EQ(rig.Opacity(b), 0.5f);
	rig.Send(InputEventType::MouseUp, rig.CenterOf(b));

	rig.ctx.SetFocusable(c, true);
	rig.ctx.SetFocus(c);
	EXPECT_FLOAT_EQ(rig.Opacity(c), 1.0f);
	rig.Send(InputEventType::MouseMove, rig.CenterOf(c));
	EXPECT_FLOAT_EQ(rig.Opacity(c), 0.25f);
}

TEST(UISelectorTest, AncestorStatesRestyleDescendants) {
	Rig rig(".card:hover .title { opacity: 0.9; } .card:active .title { opacity: 0.8; } .card:focus > * > .title { opacity: 0.7; } .card:drop .title { opacity: 0.6; }");
	UI::ElementHandle card = rig.Add({"card"});
	UI::ElementHandle title = rig.Add(rig.Add(card), {"title"});
	for (UI::ElementHandle inner : {title, NthChildOf(rig.ctx, card, 0)}) {
		rig.ctx.SetHoverable(inner, false);
	}
	const Vec2 on = rig.CenterOf(card);
	EXPECT_FLOAT_EQ(rig.Opacity(title), 1.0f);

	rig.Send(InputEventType::MouseMove, on);
	ASSERT_EQ(rig.ctx.GetHovered(), card);
	EXPECT_FLOAT_EQ(rig.Opacity(title), 0.9f);
	rig.Send(InputEventType::MouseDown, on);
	EXPECT_FLOAT_EQ(rig.Opacity(title), 0.8f);
	rig.Send(InputEventType::MouseUp, on);
	EXPECT_FLOAT_EQ(rig.Opacity(title), 0.9f);
	rig.Send(InputEventType::MouseMove, {390.0f, 290.0f});
	EXPECT_FLOAT_EQ(rig.Opacity(title), 1.0f);

	rig.ctx.SetFocusable(card, true);
	rig.ctx.SetFocus(card);
	EXPECT_FLOAT_EQ(rig.Opacity(title), 0.7f);
	rig.ctx.ClearFocus();
	EXPECT_FLOAT_EQ(rig.Opacity(title), 1.0f);

	rig.ctx.Events(card).onDragOver = [](const UI::DragPayload&) { return true; };
	rig.ctx.UpdateDragTarget(UI::DragPayload{}, on);
	EXPECT_FLOAT_EQ(rig.Opacity(title), 0.6f);
	rig.ctx.ClearDragTarget();
	EXPECT_FLOAT_EQ(rig.Opacity(title), 1.0f);
}

TEST(UISelectorTest, InheritedPointerStateReachesDescendants) {
	Rig rig(".part:hover .leaf { opacity: 0.5; }");
	UI::ElementHandle control = rig.Add();
	UI::ElementHandle part = rig.Add(control, {"part"});
	UI::ElementHandle leaf = rig.Add(part, {"leaf"});
	rig.ctx.SetHoverable(part, false);
	rig.ctx.SetHoverable(leaf, false);
	rig.ctx.SetInheritsPointerState(part, true);

	rig.Send(InputEventType::MouseMove, rig.CenterOf(control));
	ASSERT_EQ(rig.ctx.GetHovered(), control);
	EXPECT_FLOAT_EQ(rig.Opacity(leaf), 0.5f);
	rig.ctx.SetInheritsPointerState(part, false);
	EXPECT_FLOAT_EQ(rig.Opacity(leaf), 1.0f);
	rig.ctx.SetInheritsPointerState(part, true);
	EXPECT_FLOAT_EQ(rig.Opacity(leaf), 0.5f);
}

TEST(UISelectorTest, AncestorIdentityRestylesDescendants) {
	Rig rig(".dark .x { opacity: 0.5; } #menu .x { opacity: 0.25; } panel > .y { opacity: 0.75; }");
	UI::ElementHandle top = rig.Add();
	UI::ElementHandle x = rig.Add(rig.Add(top), {"x"});
	UI::ElementHandle y = rig.Add(top, {"y"});
	EXPECT_FLOAT_EQ(rig.Opacity(x), 1.0f);

	rig.ctx.AddClass(top, "dark"_hash);
	EXPECT_FLOAT_EQ(rig.Opacity(x), 0.5f);
	rig.ctx.SetId(top, "menu"_hash);
	EXPECT_FLOAT_EQ(rig.Opacity(x), 0.25f);
	rig.ctx.SetId(top, "other"_hash);
	EXPECT_FLOAT_EQ(rig.Opacity(x), 0.5f);
	rig.ctx.RemoveClass(top, "dark"_hash);
	EXPECT_FLOAT_EQ(rig.Opacity(x), 1.0f);

	EXPECT_FLOAT_EQ(rig.Opacity(y), 1.0f);
	rig.ctx.SetTypeTag(top, "panel"_hash);
	EXPECT_FLOAT_EQ(rig.Opacity(y), 0.75f);
	rig.ctx.SetTypeTag(top, "box"_hash);
	EXPECT_FLOAT_EQ(rig.Opacity(y), 1.0f);
}

TEST(UISelectorTest, MovedSubtreeRestyles) {
	Rig rig(".dark .x { opacity: 0.5; } .dark > .y { opacity: 0.25; }");
	UI::ElementHandle dark = rig.Add({"dark"});
	UI::ElementHandle light = rig.Add();
	UI::ElementHandle y = rig.Add(light, {"y"});
	UI::ElementHandle x = rig.Add(rig.Add(y), {"x"});
	EXPECT_FLOAT_EQ(rig.Opacity(x), 1.0f);
	EXPECT_FLOAT_EQ(rig.Opacity(y), 1.0f);

	rig.ctx.AppendChild(dark, y);
	EXPECT_FLOAT_EQ(rig.Opacity(x), 0.5f);
	EXPECT_FLOAT_EQ(rig.Opacity(y), 0.25f);
	rig.ctx.AppendChild(light, y);
	EXPECT_FLOAT_EQ(rig.Opacity(x), 1.0f);
	EXPECT_FLOAT_EQ(rig.Opacity(y), 1.0f);
}

TEST(UISelectorTest, SheetChangesReachDescendants) {
	Rig rig(".x { opacity: 0.75; }");
	UI::ElementHandle dark = rig.Add();
	UI::ElementHandle x = rig.Add(dark, {"x"});
	EXPECT_FLOAT_EQ(rig.Opacity(x), 0.75f);

	rig.ctx.LoadStyleSheet(".dark .x { opacity: 0.5; }");
	EXPECT_FLOAT_EQ(rig.Opacity(x), 0.75f);
	rig.ctx.AddClass(dark, "dark"_hash);
	EXPECT_FLOAT_EQ(rig.Opacity(x), 0.5f);

	rig.ctx.LoadStyleSheet("#low .z { opacity: 0.1; } * { z-index: 1; }");
	rig.ctx.RemoveClass(dark, "dark"_hash);
	EXPECT_FLOAT_EQ(rig.Opacity(x), 0.75f);
	rig.ctx.AddClass(dark, "dark"_hash);
	EXPECT_FLOAT_EQ(rig.Opacity(x), 0.5f);

	rig.ctx.ClearStyleSheets();
	EXPECT_FLOAT_EQ(rig.Opacity(x), 1.0f);
	rig.ctx.RemoveClass(dark, "dark"_hash);
	EXPECT_FLOAT_EQ(rig.Opacity(x), 1.0f);
}

TEST(UISelectorTest, OnlyAffectedDescendantsRestyle) {
	Rig rig(".dark .x { opacity: 0.5; } .other .y { opacity: 0.25; } .dark:hover .y { opacity: 0.75; } .dark.wide .z { opacity: 0.1; }");
	UI::ElementHandle top = rig.Add();
	Vector<UI::ElementHandle> all{GetMemoryResource(MemTag::Debug)};
	all.push_back(top);
	for (int i = 0; i < 12; ++i) {
		all.push_back(rig.Add(i % 2 == 0 ? top : all.back()));
	}
	rig.ctx.AddClass(all[3], "x"_hash);
	rig.ctx.AddClass(all[8], "x"_hash);
	rig.ctx.AddClass(all[5], "y"_hash);
	rig.ctx.AddClass(all[7], "z"_hash);
	rig.CenterOf(top);

	auto recalcs = [&](auto&& change) {
		rig.ctx.ResetStyleStats();
		change();
		for (UI::ElementHandle element : all) {
			rig.ctx.GetComputedStyle(element);
		}
		return rig.ctx.GetStyleStats().recalcs;
	};
	EXPECT_EQ(recalcs([&] { rig.ctx.AddClass(top, "dark"_hash); }), 4u);
	EXPECT_FLOAT_EQ(rig.Opacity(all[3]), 0.5f);
	EXPECT_FLOAT_EQ(rig.Opacity(all[8]), 0.5f);
	EXPECT_EQ(recalcs([&] { rig.ctx.AddClass(top, "unused"_hash); }), 1u);
	EXPECT_EQ(recalcs([&] { rig.ctx.RemoveClass(top, "unused"_hash); }), 1u);
	EXPECT_EQ(recalcs([&] { rig.ctx.SetId(top, "unused"_hash); }), 1u);
	EXPECT_EQ(recalcs([&] { rig.ctx.SetTypeTag(top, "unused"_hash); }), 1u);
	rig.ctx.SetFocusable(top, true);
	EXPECT_EQ(recalcs([&] { rig.ctx.SetFocus(top); }), 2u);
	EXPECT_EQ(recalcs([&] { rig.ctx.AddClass(all[3], "dark"_hash); }), 1u);
	EXPECT_EQ(recalcs([&] { rig.ctx.AppendChild(rig.ctx.GetRoot(), top); }), 4u);
}

TEST(UISelectorTest, FlatSheetRestylesOneElement) {
	Rig rig(".dark { opacity: 0.5; } .x { opacity: 0.25; } .x:hover { opacity: 0.75; }");
	UI::ElementHandle top = rig.Add();
	UI::ElementHandle x = rig.Add(rig.Add(top), {"x"});
	rig.CenterOf(top);

	rig.ctx.ResetStyleStats();
	rig.ctx.AddClass(top, "dark"_hash);
	rig.ctx.SetId(top, "top"_hash);
	EXPECT_FLOAT_EQ(rig.Opacity(x), 0.25f);
	EXPECT_FLOAT_EQ(rig.Opacity(top), 0.5f);
	EXPECT_EQ(rig.ctx.GetStyleStats().recalcs, 1u);
}

TEST(UISelectorTest, CommentsAddNoSpace) {
	Rig rig(".a/* x */.b { opacity: 0.5; } .c /* , > { */ .d { opacity: 0.25; } /* .h */ .e/**/>/**/.f /* end */ { opacity: 0.75; }");
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add({"a", "b"})), 0.5f);
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add(rig.Add({"a"}), {"b"})), 1.0f);
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add(rig.Add({"c"}), {"d"})), 0.25f);
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add(rig.Add({"e"}), {"f"})), 0.75f);
	EXPECT_FLOAT_EQ(rig.Opacity(rig.Add(rig.Add(rig.Add({"e"})), {"f"})), 1.0f);
}

TEST(UISelectorTest, UnsupportedSelectorsHaveReasons) {
	struct Refusal {
		std::string_view selector;
		std::string_view reason;
	};
	constexpr Refusal Refusals[] = {
		{".a:disabled", "unknown pseudo-class ':disabled', use :hover/:active/:focus/:drop"},
		{".a:not(.b)", "unknown pseudo-class ':not', use :hover/:active/:focus/:drop"},
		{".a + .b", "unexpected '+'"},
		{".a ~ .b", "unexpected '~'"},
		{".a > > .b", "unexpected '>'"},
		{"> .a", "unexpected '>'"},
		{".a >", "unexpected end"},
		{".a/**/b", "unexpected 'b'"},
		{"a::before", "unexpected ':'"},
		{"[name]", "unexpected '['"},
		{"@media x", "unexpected '@'"},
		{"50%", "unexpected '%'"},
		{".a..b", "unexpected '.'"},
		{".", "unexpected end"},
		{"#a#b", "2 ids"},
		{".a.b.c.d.e", "more than 4 classes"},
		{".a, , .b", "empty selector"},
		{".a,", "empty selector"},
		{"", "empty selector"},
		{" \n ", "empty selector"},
	};
	for (const Refusal& refusal : Refusals) {
		UI::StyleSheet sheet;
		Vector<UI::StyleSheetError> errors{GetMemoryResource(MemTag::Debug)};
		sheet.Parse(str(refusal.selector) + "{ opacity: 0.5; }\n.fine {}", &errors);
		ASSERT_EQ(sheet.GetRules().size(), 1u) << refusal.selector;
		EXPECT_EQ(sheet.GetRules()[0].target.classes[0], "fine"_hash) << refusal.selector;
		ASSERT_EQ(errors.size(), 1u) << refusal.selector;
		EXPECT_EQ(errors[0].reason, refusal.reason) << refusal.selector;
	}

	for (std::string_view fine : {".a.b.c.d.a", "#a#a", ".5x", "*", ":hover", "*:focus > *", ".caf\xC3\xA9", "a-b_c.d"}) {
		UI::StyleSheet sheet;
		Vector<UI::StyleSheetError> errors{GetMemoryResource(MemTag::Debug)};
		sheet.Parse(str(fine) + "{}", &errors);
		EXPECT_EQ(sheet.GetRules().size(), 1u) << fine;
		EXPECT_TRUE(errors.empty()) << fine;
	}
}

TEST(UISelectorTest, ErrorHasLineAndSelector) {
	UI::StyleSheet sheet;
	Vector<UI::StyleSheetError> errors{GetMemoryResource(MemTag::Debug)};
	sheet.Parse("/* 1\n 2 */ .fine { opacity: 0.1; }\n.a,\n  .b:checked,\n.c { opacity: 0.2; }\n.d ? .e {}\n{}", &errors);
	ASSERT_EQ(sheet.GetRules().size(), 1u);
	ASSERT_EQ(errors.size(), 3u);
	EXPECT_EQ(errors[0].selector, ".b:checked");
	EXPECT_EQ(errors[0].line, 4u);
	EXPECT_EQ(errors[1].selector, ".d ? .e");
	EXPECT_EQ(errors[1].line, 6u);
	EXPECT_EQ(errors[2].line, 7u);
}

TEST(UISelectorTest, SheetStringWarnsAndSkips) {
	JobSystem::Initialize();
	LogManager::Initialize({false, false});
	auto sink = std::make_shared<MessageSink>();
	LogManager::AddSink(sink);
	{
		Rig rig(".a:checked { opacity: 0.5; }\n.a { opacity: 0.25; }");
		EXPECT_FLOAT_EQ(rig.Opacity(rig.Add({"a"})), 0.25f);
	}
	LogManager::Terminate();
	JobSystem::Terminate();
	EXPECT_EQ(sink->Count("stylesheet: ignoring '.a:checked' on line 1 (unknown pseudo-class ':checked', use :hover/:active/:focus/:drop)"), 1u);
}

namespace {

	constexpr std::string_view ClassNames[] = {"a", "b", "c"};
	constexpr std::string_view IdNames[] = {"x", "y"};
	constexpr std::string_view TagNames[] = {"p", "q"};
	constexpr std::string_view StateNames[] = {"hover", "active", "focus", "drop"};
	constexpr std::string_view Declarations[][2] = {
		{"opacity", "0.5"},
		{"z-index", "3"},
		{"border-radius", "3px"},
		{"background-color", "#010203"},
		{"cursor", "crosshair"},
		{"text-overflow", "clip"},
		{"border-color", "#040506"},
		{"flex-shrink", "0.5"},
	};

	struct Part {
		i32 tag = -1;
		i32 id = -1;
		u32 classes = 0;
		u32 states = 0;
		bool isParent = false;
	};

	struct RandomSheet {
		std::vector<std::vector<Part>> selectors;
		str text;
	};

	class Dice {
	public:
		explicit Dice(u32 seed) : _engine(seed) {}
		u32 Roll(u32 sides) { return static_cast<u32>(_engine() % sides); }
	private:
		std::mt19937 _engine;
	};

	RandomSheet MakeSheet(Dice& dice) {
		RandomSheet out;
		for (const auto& declaration : Declarations) {
			std::vector<Part> parts(1 + dice.Roll(3));
			str text;
			for (size_t i = 0; i < parts.size(); ++i) {
				Part& part = parts[i];
				if (dice.Roll(7) == 0) {
					part.tag = static_cast<i32>(dice.Roll(2));
					text += TagNames[part.tag];
				} else if (dice.Roll(4) == 0) {
					text += "*";
				}
				if (dice.Roll(12) == 0) {
					part.id = static_cast<i32>(dice.Roll(2));
					text += str("#") + str(IdNames[part.id]);
				}
				for (u32 k = 0; k < 3; ++k) {
					if (dice.Roll(4) == 0) {
						part.classes |= 1u << k;
						text += str(".") + str(ClassNames[k]);
					}
				}
				for (u32 k = 0; k < 4; ++k) {
					if (dice.Roll(16) == 0) {
						part.states |= 1u << k;
						text += str(":") + str(StateNames[k]);
					}
				}
				if (part.tag < 0 && part.id < 0 && part.classes == 0 && part.states == 0 && (text.empty() || text.back() != '*')) {
					part.classes = 1;
					text += ".a";
				}
				if (i + 1 < parts.size()) {
					part.isParent = dice.Roll(2) == 0;
					text += part.isParent ? (dice.Roll(2) == 0 ? ">" : " > ") : "  ";
				}
			}
			out.selectors.push_back(parts);
			out.text += text + " { " + str(declaration[0]) + ": " + str(declaration[1]) + "; }\n";
		}
		return out;
	}

	bool PartApplies(const UI::Context& ctx, const Part& part, UI::ElementHandle handle) {
		const UI::Element& element = *ctx.GetElement(handle);
		if (part.tag >= 0 && element.typeTag != StringHash(TagNames[part.tag])) {
			return false;
		}
		if (part.id >= 0 && element.id != StringHash(IdNames[part.id])) {
			return false;
		}
		for (u32 k = 0; k < 3; ++k) {
			if ((part.classes >> k & 1u) != 0 && !ctx.HasClass(handle, StringHash(ClassNames[k]))) {
				return false;
			}
		}
		if (part.states == 0) {
			return true;
		}
		UI::ElementFlags pointer = element.flags;
		for (const UI::Element* walk = &element; HasFlag(walk->flags, UI::ElementFlags::InheritsPointerState) && walk->parent != UI::INVALID_UI_INDEX;) {
			walk = ctx.GetElement(ctx.MakeHandle(walk->parent));
			pointer |= walk->flags;
		}
		const bool on[4] = {HasFlag(pointer, UI::ElementFlags::Hovered), HasFlag(pointer, UI::ElementFlags::Pressed),
							HasFlag(element.flags, UI::ElementFlags::Focused), HasFlag(element.flags, UI::ElementFlags::DropHover)};
		for (u32 k = 4; k-- > 0;) {
			const bool wanted = (part.states >> k & 1u) != 0;
			if (wanted && !on[k]) {
				return false;
			}
		}
		for (u32 k = 4; k-- > 0;) {
			if (on[k]) {
				return (part.states >> k & 1u) != 0;
			}
		}
		return false;
	}

	bool SelectorApplies(const UI::Context& ctx, std::span<const Part> parts, UI::ElementHandle handle) {
		if (!PartApplies(ctx, parts.back(), handle)) {
			return false;
		}
		if (parts.size() == 1) {
			return true;
		}
		const std::span<const Part> rest = parts.first(parts.size() - 1);
		for (u32 parent = ctx.GetElement(handle)->parent; parent != UI::INVALID_UI_INDEX;) {
			const UI::ElementHandle up = ctx.MakeHandle(parent);
			if (SelectorApplies(ctx, rest, up)) {
				return true;
			}
			if (rest.back().isParent) {
				return false;
			}
			parent = ctx.GetElement(up)->parent;
		}
		return false;
	}

} // anonymous namespace

TEST(UISelectorTest, RandomEditsMatchAnIndependentMatcher) {
	Dice dice(20261224);
	u32 applied = 0;
	u32 nested = 0;
	for (u32 round = 0; round < 100; ++round) {
		const RandomSheet sheet = MakeSheet(dice);
		Rig rig(sheet.text);
		UI::StyleSheet parsed;
		Vector<UI::StyleSheetError> errors{GetMemoryResource(MemTag::Debug)};
		parsed.Parse(sheet.text, &errors);
		ASSERT_TRUE(errors.empty()) << sheet.text;

		std::vector<UI::ElementHandle> elements{rig.ctx.GetRoot()};
		for (u32 i = 0; i < 12; ++i) {
			UI::ElementHandle element = MakeChild(rig.ctx, elements[dice.Roll(static_cast<u32>(elements.size()))], {});
			UI::Style style;
			style.padding = UI::Edges::All(4.0f);
			rig.ctx.SetStyle(element, style);
			rig.ctx.SetFocusable(element, true);
			rig.ctx.Events(element).onDragOver = [](const UI::DragPayload&) { return true; };
			for (u32 k = 0; k < 3; ++k) {
				if (dice.Roll(2) == 0) {
					rig.ctx.AddClass(element, StringHash(ClassNames[k]));
				}
			}
			elements.push_back(element);
		}
		auto any = [&] { return elements[1 + dice.Roll(static_cast<u32>(elements.size()) - 1)]; };
		auto point = [&] {
			rig.ctx.Update();
			const UI::Rect box = rig.ctx.GetLayout(any()).borderBox;
			return Vec2{box.x + 1.0f + static_cast<f32>(dice.Roll(4)), box.y + 1.0f + static_cast<f32>(dice.Roll(4))};
		};

		for (u32 step = 0; step < 50; ++step) {
			const UI::ElementHandle element = any();
			switch (dice.Roll(11)) {
			case 0:
			case 1:
				rig.ctx.AddClass(element, StringHash(ClassNames[dice.Roll(3)]));
				break;
			case 2:
				rig.ctx.RemoveClass(element, StringHash(ClassNames[dice.Roll(3)]));
				break;
			case 3:
				rig.ctx.SetId(element, dice.Roll(3) == 0 ? StringHash{} : StringHash(IdNames[dice.Roll(2)]));
				break;
			case 4:
				rig.ctx.SetTypeTag(element, StringHash(TagNames[dice.Roll(2)]));
				break;
			case 5: {
				const UI::ElementHandle parent = elements[dice.Roll(static_cast<u32>(elements.size()))];
				bool cycle = false;
				for (UI::ElementHandle walk = parent; walk.IsValid();) {
					cycle |= walk == element;
					const u32 up = rig.ctx.GetElement(walk)->parent;
					walk = up == UI::INVALID_UI_INDEX ? UI::ElementHandle{} : rig.ctx.MakeHandle(up);
				}
				if (!cycle) {
					rig.ctx.AppendChild(parent, element);
				}
				break;
			}
			case 6:
				rig.Send(InputEventType::MouseMove, point());
				break;
			case 7:
				rig.Send(dice.Roll(2) == 0 ? InputEventType::MouseDown : InputEventType::MouseUp, point());
				break;
			case 8:
				rig.ctx.SetFocus(element);
				break;
			case 9:
				if (dice.Roll(2) == 0) {
					rig.ctx.UpdateDragTarget(UI::DragPayload{}, point());
				} else {
					rig.ctx.ClearDragTarget();
				}
				break;
			default:
				rig.ctx.SetInheritsPointerState(element, dice.Roll(2) == 0);
				break;
			}

			for (const UI::ElementHandle handle : elements) {
				Vector<UI::StyleSelectorPart> path{GetMemoryResource(MemTag::Debug)};
				rig.ctx.GetStylePath(handle, path);
				const UI::Style& style = rig.ctx.GetComputedStyle(handle);
				for (size_t i = 0; i < std::size(Declarations); ++i) {
					const bool wanted = SelectorApplies(rig.ctx, sheet.selectors[i], handle);
					char text[UI::MAX_STYLE_VALUE_TEXT];
					char expected[UI::MAX_STYLE_VALUE_TEXT];
					UI::Style reference = rig.ctx.GetStyle(handle);
					if (wanted) {
						UI::ApplyStyleDeclaration(reference, StringHash(Declarations[i][0]), Declarations[i][1], nullptr);
					}
					ASSERT_EQ(UI::ReadStyleProperty(style, StringHash(Declarations[i][0]), text, sizeof(text)),
							  UI::ReadStyleProperty(reference, StringHash(Declarations[i][0]), expected, sizeof(expected)))
						<< "round " << round << " step " << step << "\n"
						<< sheet.text;
					applied += wanted ? 1 : 0;
					nested += wanted && sheet.selectors[i].size() > 1 ? 1 : 0;
				}
				for (const UI::StyleRule& rule : parsed.GetRules()) {
					size_t at = 0;
					while (StringHash(Declarations[at][0]) != rule.properties[0].name) {
						++at;
					}
					ASSERT_EQ(UI::StyleSheet::Matches(rule, path), SelectorApplies(rig.ctx, sheet.selectors[at], handle)) << sheet.text;
				}
			}
		}
	}
	EXPECT_GT(applied, 20000u);
	EXPECT_GT(nested, 5000u);
}
