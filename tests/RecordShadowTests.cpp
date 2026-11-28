#include "graphics/host_gpu/renderer/recordShadowModel.h"

#include <array>
#include <cstdio>
#include <cstdlib>

namespace {

using Libs::Graphics::RecordShadowModel;
using M = RecordShadowModel;

int g_failures = 0;

void Check(bool condition, const char* what) {
	if (!condition) {
		std::fprintf(stderr, "FAILED: %s\n", what);
		g_failures++;
	}
}

constexpr uint32_t kAll  = M::Pipeline | M::PushConstants | M::VertexIndex;
constexpr uint32_t kVs   = 0x1;
constexpr uint32_t kPs   = 0x10;
constexpr uint32_t kVsPs = kVs | kPs;
constexpr uint64_t kCmd  = 0x1000;
constexpr uint64_t kLayA = 0xA0;
constexpr uint64_t kLayB = 0xB0;

void TestDisabledNeverSkips() {
	M m;
	(void)m.BeginDraw(kCmd, 1, kLayA, 0);
	Check(!m.RedundantPipeline(7), "mask 0: pipeline");
	Check(!m.RedundantPipeline(7), "mask 0: same pipeline again");
	const uint32_t data[4] {1, 2, 3, 4};
	Check(!m.RedundantPush(kLayA, kVs, sizeof(data), data), "mask 0: push");
	Check(!m.RedundantPush(kLayA, kVs, sizeof(data), data), "mask 0: same push again");
	const uint64_t b[1] {5}, o[1] {0}, s[1] {64};
	Check(!m.RedundantVertex(1, b, o, s), "mask 0: vertex");
	Check(!m.RedundantVertex(1, b, o, s), "mask 0: same vertex again");
	Check(!m.RedundantIndex(9, 0, 1), "mask 0: index");
	Check(!m.RedundantIndex(9, 0, 1), "mask 0: same index again");
}

void TestPipelineWithinPass() {
	M m;
	Check(m.BeginDraw(kCmd, 1, kLayA, kAll), "first draw resets");
	Check(!m.RedundantPipeline(7), "first bind issues");
	Check(!m.BeginDraw(kCmd, 1, kLayA, kAll), "same pass keeps state");
	Check(m.RedundantPipeline(7), "same pipeline in the same pass is skipped");
	Check(!m.RedundantPipeline(8), "another pipeline issues");
	Check(!m.RedundantPipeline(7), "and the old one issues again");
}

void TestPassOrCommandBufferChangeForgets() {
	M m;
	(void)m.BeginDraw(kCmd, 1, kLayA, kAll);
	(void)m.RedundantPipeline(7);
	const uint32_t data[2] {1, 2};
	(void)m.RedundantPush(kLayA, kVs, sizeof(data), data);
	const uint64_t b[1] {5}, o[1] {0}, s[1] {64};
	(void)m.RedundantVertex(1, b, o, s);
	(void)m.RedundantIndex(9, 0, 1);

	Check(m.BeginDraw(kCmd, 2, kLayA, kAll), "a new pass serial resets");
	Check(!m.RedundantPipeline(7), "pipeline forgotten across passes");
	Check(!m.RedundantPush(kLayA, kVs, sizeof(data), data), "push forgotten across passes");
	Check(!m.RedundantVertex(1, b, o, s), "vertex forgotten across passes");
	Check(!m.RedundantIndex(9, 0, 1), "index forgotten across passes");

	(void)m.RedundantPipeline(7);
	Check(m.BeginDraw(kCmd + 8, 2, kLayA, kAll), "a new command buffer resets");
	Check(!m.RedundantPipeline(7), "pipeline forgotten across command buffers");
}

void TestMaskToggleForgets() {
	M m;
	(void)m.BeginDraw(kCmd, 1, kLayA, kAll);
	(void)m.RedundantPipeline(7);
	(void)m.BeginDraw(kCmd, 1, kLayA, 0); // draws recorded without the shadow
	Check(m.BeginDraw(kCmd, 1, kLayA, kAll), "re-enabling in the same pass resets");
	Check(!m.RedundantPipeline(7), "nothing is assumed about the unshadowed draws");
}

void TestPushConstants() {
	M m;
	(void)m.BeginDraw(kCmd, 1, kLayA, kAll);
	std::array<uint32_t, 32> full {1, 2, 3};
	Check(!m.RedundantPush(kLayA, kVsPs, sizeof(full), full.data()), "first push issues");
	Check(m.RedundantPush(kLayA, kVsPs, sizeof(full), full.data()), "identical push skipped");
	auto changed = full;
	changed[5]   = 99;
	Check(!m.RedundantPush(kLayA, kVsPs, sizeof(changed), changed.data()), "changed bytes issue");
	Check(m.RedundantPush(kLayA, kVsPs, sizeof(changed), changed.data()), "and are then skipped");

	// A shorter push that matches the head of what is in effect is redundant.
	Check(m.RedundantPush(kLayA, kVsPs, 8, changed.data()), "prefix of the known bytes is skipped");
	// A shorter push with new bytes overwrites only its range: the tail stays known.
	const uint32_t head[2] {7, 8};
	Check(!m.RedundantPush(kLayA, kVsPs, sizeof(head), head), "new head issues");
	Check(m.RedundantPush(kLayA, kVsPs, sizeof(head), head), "new head then skipped");
	auto expect = changed;
	expect[0]   = 7;
	expect[1]   = 8;
	Check(m.RedundantPush(kLayA, kVsPs, sizeof(expect), expect.data()),
	      "the tail left by the earlier push is still known");
}

void TestPushStageOverlapInvalidates() {
	M m;
	(void)m.BeginDraw(kCmd, 1, kLayA, kAll);
	const uint32_t a[4] {1, 2, 3, 4};
	const uint32_t b[4] {9, 9, 9, 9};
	Check(!m.RedundantPush(kLayA, kVs, sizeof(a), a), "vs push");
	Check(!m.RedundantPush(kLayA, kPs, sizeof(b), b), "ps push (no shared stage)");
	Check(m.RedundantPush(kLayA, kVs, sizeof(a), a), "disjoint stages keep each other");
	// A push to both stages overwrites the vs-only bytes.
	Check(!m.RedundantPush(kLayA, kVsPs, sizeof(b), b), "vs+ps push issues");
	Check(!m.RedundantPush(kLayA, kVs, sizeof(a), a), "vs bytes were overwritten by the shared push");
}

void TestPushLayoutChangeForgets() {
	M m;
	(void)m.BeginDraw(kCmd, 1, kLayA, kAll);
	const uint32_t a[4] {1, 2, 3, 4};
	(void)m.RedundantPush(kLayA, kVs, sizeof(a), a);
	Check(!m.BeginDraw(kCmd, 1, kLayB, kAll), "a layout change alone is not a full reset");
	Check(!m.RedundantPush(kLayB, kVs, sizeof(a), a), "push constants forgotten for the new layout");
	Check(m.RedundantPush(kLayB, kVs, sizeof(a), a), "then tracked for it");
	(void)m.BeginDraw(kCmd, 1, kLayA, kAll);
	Check(!m.RedundantPush(kLayA, kVs, sizeof(a), a), "and forgotten again when switching back");
}

void TestOversizedPushIsNotTracked() {
	M m;
	(void)m.BeginDraw(kCmd, 1, kLayA, kAll);
	const std::array<uint32_t, 64> big {};
	const uint32_t                 small[2] {1, 2};
	(void)m.RedundantPush(kLayA, kVs, sizeof(small), small);
	Check(!m.RedundantPush(kLayA, kVs, sizeof(big), big.data()), "oversized push issues");
	Check(!m.RedundantPush(kLayA, kVs, sizeof(small), small), "and invalidates what it overwrote");
}

void TestVertexAndIndex() {
	M m;
	(void)m.BeginDraw(kCmd, 1, kLayA, kAll);
	const uint64_t b2[2] {5, 6}, o2[2] {0, 16}, s2[2] {64, 128};
	Check(!m.RedundantVertex(2, b2, o2, s2), "first vertex bind issues");
	Check(m.RedundantVertex(2, b2, o2, s2), "same bindings skipped");
	Check(m.RedundantVertex(1, b2, o2, s2), "a prefix of the bound slots is skipped");
	const uint64_t b2b[2] {5, 7};
	Check(!m.RedundantVertex(2, b2b, o2, s2), "a changed slot issues");
	const uint64_t o2b[2] {0, 32};
	Check(!m.RedundantVertex(2, b2b, o2b, s2), "a changed offset issues");
	const uint64_t s2b[2] {64, 256};
	Check(!m.RedundantVertex(2, b2b, o2b, s2b), "a changed size issues");
	const uint64_t b3[3] {5, 7, 8}, o3[3] {0, 32, 0}, s3[3] {64, 256, 4};
	Check(!m.RedundantVertex(3, b3, o3, s3), "binding more slots than before issues");
	Check(m.RedundantVertex(3, b3, o3, s3), "then skipped");

	std::array<uint64_t, 17> many {};
	Check(!m.RedundantVertex(17, many.data(), many.data(), many.data()), "too many slots: not tracked");
	Check(!m.RedundantVertex(3, b3, o3, s3), "and the old state is forgotten");

	Check(!m.RedundantIndex(9, 0, 1), "first index bind issues");
	Check(m.RedundantIndex(9, 0, 1), "same index bind skipped");
	Check(!m.RedundantIndex(9, 64, 1), "changed offset issues");
	Check(!m.RedundantIndex(9, 64, 0), "changed type issues");
	Check(!m.RedundantIndex(10, 64, 0), "changed buffer issues");
}

void TestPerBitSelection() {
	M m;
	(void)m.BeginDraw(kCmd, 1, kLayA, M::Pipeline);
	const uint32_t a[2] {1, 2};
	const uint64_t b[1] {5}, o[1] {0}, s[1] {64};
	(void)m.RedundantPipeline(7);
	(void)m.RedundantPush(kLayA, kVs, sizeof(a), a);
	(void)m.RedundantVertex(1, b, o, s);
	Check(m.RedundantPipeline(7), "pipeline bit on");
	Check(!m.RedundantPush(kLayA, kVs, sizeof(a), a), "push bit off");
	Check(!m.RedundantVertex(1, b, o, s), "vertex bit off");
}

} // namespace

int main() {
	TestDisabledNeverSkips();
	TestPipelineWithinPass();
	TestPassOrCommandBufferChangeForgets();
	TestMaskToggleForgets();
	TestPushConstants();
	TestPushStageOverlapInvalidates();
	TestPushLayoutChangeForgets();
	TestOversizedPushIsNotTracked();
	TestVertexAndIndex();
	TestPerBitSelection();
	if (g_failures != 0) {
		std::fprintf(stderr, "%d failure(s)\n", g_failures);
		return EXIT_FAILURE;
	}
	std::printf("record_shadow_tests: all passed\n");
	return EXIT_SUCCESS;
}
