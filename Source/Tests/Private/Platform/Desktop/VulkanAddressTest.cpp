#include "TestsPCH.h"

#include "DeviceLossHarness.h"
#include "TestPlatform.h"

#include "Graphics/FaultAddress.h"

#include "Shalltear/Core/Graphics/RHICommandList.h"
#include "Shalltear/Core/Graphics/RHIDevice.h"
#include "Shalltear/Core/Graphics/RHISwapChain.h"
#include "Shalltear/Core/Graphics/RHITypes.h"
#include "Shalltear/Core/Window.h"

#include <map>

using namespace Shalltear;
using RHI::AddressRange;
using RHI::BufferUsage;
using RHI::DescribeAddress;
using RHI::TextureUsage;

namespace {

	constexpr const char* NO_REPORTS = "driver doesn't report addresses";

	bool ReportsAddresses(const RHI::Device& device) {
		return device.BuildReport().find("optional VK_EXT_device_address_binding_report: yes") != str::npos;
	}

	RHI::BufferHandle MakeBuffer(RHI::Device& device, u64 bytes, const char* name,
								 BufferUsage usage = BufferUsage::Storage | BufferUsage::DeviceAddress | BufferUsage::TransferDst) {
		RHI::BufferDesc desc;
		desc.size = bytes;
		desc.usage = usage;
		desc.debugName = name;
		return device.CreateBufferResource(desc);
	}

	RHI::TextureHandle MakeTexture(RHI::Device& device, i32 size, const char* name, TextureUsage usage = TextureUsage::Sampled | TextureUsage::TransferDst) {
		RHI::TextureDesc desc;
		desc.size = {size, size};
		desc.format = RHI::Format::RGBA8Unorm;
		desc.usage = usage;
		desc.debugName = name;
		return device.CreateTextureResource(desc);
	}

	AddressRange RangeOf(const RHI::Device& device, RHI::BufferHandle buffer) {
		return RHI::GetBufferIdentities(device)[buffer.index].range;
	}

	AddressRange RangeOf(const RHI::Device& device, RHI::TextureHandle texture) {
		return RHI::GetTextureIdentities(device)[texture.index].range;
	}

	str SizeText(const AddressRange& range) {
		return std::to_string(range.size) + " B";
	}

	bool Overlap(const AddressRange& a, const AddressRange& b) {
		return a.base < b.base + b.size && b.base < a.base + a.size;
	}

	void ExpectDestroyed(const RHI::Device& device, u64 address, const str& resource) {
		const str text = DescribeAddress(device, address, 1);
		EXPECT_TRUE(text.starts_with(resource + ", destroyed ")) << text;
		EXPECT_TRUE(text.ends_with(" ms ago)")) << text;
	}

	class VulkanAddressFixture : public ::testing::Test {
	protected:
		RHI::Device* _device = nullptr;

		void SetUp() override {
			RHI::DeviceDesc desc;
			desc.headless = true;
			_device = RHI::Device::Create(desc);
			if (!_device) {
				GTEST_SKIP() << "no Vulkan ICD available";
			}
		}

		void TearDown() override {
			if (_device) {
				RHI::Device::Destroy(_device);
			}
		}
	};

	class VulkanAddressWindowFixture : public ::testing::Test {
	protected:
		RHI::Device* _device = nullptr;

		void SetUp() override {
			if (!TestPlatform::HasDisplay()) {
				GTEST_SKIP() << "no display in this process";
			}
			_device = RHI::Device::Create({});
			if (!_device) {
				GTEST_SKIP() << "no Vulkan device that can present";
			}
			WindowSystem::Initialize();
		}

		void TearDown() override {
			if (_device) {
				WindowSystem::Terminate();
				RHI::Device::Destroy(_device);
			}
		}
	};

} // anonymous namespace

TEST_F(VulkanAddressFixture, BufferNamedOnceDestroyedToo) {
	RHI::BufferHandle sparks = MakeBuffer(*_device, 65536, "Sparks");
	RHI::BufferHandle unnamed = MakeBuffer(*_device, 4096, nullptr);
	ASSERT_TRUE(sparks.IsValid() && unnamed.IsValid());
	const u64 address = _device->GetBufferDeviceAddress(sparks);
	EXPECT_EQ(DescribeAddress(*_device, address, 1), "buffer 'Sparks' (65536 B)");
	EXPECT_EQ(DescribeAddress(*_device, address + 65535, 1), "buffer 'Sparks' (65536 B)");
	EXPECT_EQ(DescribeAddress(*_device, _device->GetBufferDeviceAddress(unnamed), 1), "buffer (4096 B)");
	EXPECT_EQ(DescribeAddress(*_device, 0, 1), "null address");
	EXPECT_EQ(DescribeAddress(*_device, 0x00007FDEAD000000ull, 1), ReportsAddresses(*_device) ? "no known resource" : "no known buffer");

	_device->DestroyResource(sparks);
	ExpectDestroyed(*_device, address, "buffer 'Sparks' (65536 B");
	_device->DestroyResource(unnamed);
}

TEST_F(VulkanAddressFixture, UploadBlockNamed) {
	_device->BeginFrame();
	const RHI::TransientAllocation upload = _device->AllocateTransient(256);
	const u64 address = _device->GetBufferDeviceAddress(upload.buffer) + upload.offset;
	_device->EndFrame();
	EXPECT_EQ(DescribeAddress(*_device, address, 1), "buffer 'UploadRingBlock' (4194304 B)");

	_device->SimulateLoss();
	ASSERT_TRUE(_device->Recover());
	EXPECT_EQ(DescribeAddress(*_device, address, 1).find("UploadRingBlock"), str::npos);
}

TEST_F(VulkanAddressFixture, ReportedRangesApart) {
	const char* names[] = {"First", "Second", "Third", "Target"};
	RHI::TextureHandle textures[] = {MakeTexture(*_device, 64, names[0]), MakeTexture(*_device, 128, names[1]), MakeTexture(*_device, 64, names[2]),
									 MakeTexture(*_device, 1024, names[3], TextureUsage::RenderTarget)};
	RHI::BufferHandle readback = MakeBuffer(*_device, 5000, "Readback", BufferUsage::TransferDst);
	const AddressRange ranges[] = {RangeOf(*_device, textures[0]), RangeOf(*_device, textures[1]), RangeOf(*_device, textures[2]),
								   RangeOf(*_device, textures[3]), RangeOf(*_device, readback)};
	const u64 leastSizes[] = {64 * 64 * 4, 128 * 128 * 4, 64 * 64 * 4, 1024 * 1024 * 4, 5000};
	const bool reported = ReportsAddresses(*_device);
	for (u32 i = 0; i < std::size(ranges); ++i) {
		if (!reported) {
			EXPECT_EQ(ranges[i].size, 0u) << i;
			continue;
		}
		EXPECT_GE(ranges[i].size, leastSizes[i]) << i;
		EXPECT_LT(ranges[i].size, leastSizes[i] * 4 + 65536) << i;
		const str named = (i < 4 ? "texture '" + str(names[i]) : str("buffer 'Readback")) + "' (" + SizeText(ranges[i]) + ")";
		EXPECT_EQ(DescribeAddress(*_device, ranges[i].base, 1), named);
		EXPECT_EQ(DescribeAddress(*_device, ranges[i].base + ranges[i].size - 1, 1), named);
		for (u32 other = 0; other < i; ++other) {
			EXPECT_FALSE(Overlap(ranges[i], ranges[other])) << i << " " << other;
		}
	}
	for (RHI::TextureHandle texture : textures) {
		_device->DestroyResource(texture);
	}
	_device->DestroyResource(readback);
	if (!reported) {
		GTEST_SKIP() << NO_REPORTS;
	}
	ExpectDestroyed(*_device, ranges[1].base, "texture 'Second' (" + SizeText(ranges[1]));
	ExpectDestroyed(*_device, ranges[4].base, "buffer 'Readback' (" + SizeText(ranges[4]));
}

TEST_F(VulkanAddressFixture, RebuildKeepsNames) {
	RHI::BufferHandle doomed = MakeBuffer(*_device, 65536, "Doomed");
	RHI::BufferHandle sparks = MakeBuffer(*_device, 65536, "Sparks");
	RHI::TextureHandle atlas = MakeTexture(*_device, 64, "Atlas");
	ASSERT_TRUE(doomed.IsValid() && sparks.IsValid() && atlas.IsValid());
	const u64 doomedAddress = _device->GetBufferDeviceAddress(doomed);
	const u64 oldAddress = _device->GetBufferDeviceAddress(sparks);
	_device->DestroyResource(doomed);

	_device->SimulateLoss();
	ExpectDestroyed(*_device, doomedAddress, "buffer 'Doomed' (65536 B");
	EXPECT_EQ(DescribeAddress(*_device, oldAddress, 1), "buffer 'Sparks' (65536 B)");
	RHI::BufferHandle late = MakeBuffer(*_device, 4096, "Late");
	ASSERT_TRUE(_device->Recover());

	EXPECT_EQ(DescribeAddress(*_device, _device->GetBufferDeviceAddress(sparks), 1), "buffer 'Sparks' (65536 B)");
	EXPECT_EQ(DescribeAddress(*_device, _device->GetBufferDeviceAddress(late), 1), "buffer 'Late' (4096 B)");
	EXPECT_EQ(DescribeAddress(*_device, doomedAddress, 1).find("Doomed"), str::npos);
	const AddressRange range = RangeOf(*_device, atlas);
	EXPECT_EQ(range.size > 0, ReportsAddresses(*_device));
	if (range.size > 0) {
		EXPECT_EQ(DescribeAddress(*_device, range.base, 1), "texture 'Atlas' (" + SizeText(range) + ")");
	}

	_device->DestroyResource(sparks);
	_device->DestroyResource(late);
	_device->DestroyResource(atlas);
}

TEST(VulkanAddressValidationTest, LayerAcceptsReports) {
	DeviceLossTest::ScopedLog log;
	RHI::DeviceDesc desc;
	desc.headless = true;
	desc.enableValidation = true;
	RHI::Device* device = RHI::Device::Create(desc);
	if (!device) {
		GTEST_SKIP() << "no Vulkan ICD available";
	}
	const bool layerLoaded = TestPlatform::FindLoadedLibrary("VkLayer_khronos_validation" SLT_TEST_DLL_SUFFIX) != nullptr;
	RHI::TextureHandle atlas = MakeTexture(*device, 64, "Atlas");
	EXPECT_EQ(RangeOf(*device, atlas).size > 0, ReportsAddresses(*device));
	device->DestroyResource(atlas);
	RHI::Device::Destroy(device);
	const DeviceLossTest::LogSink& seen = log.Delivered();
	EXPECT_EQ(seen.CountAtLeast(LogLevel::Error), 0u) << seen.Joined();
	if (!layerLoaded) {
		GTEST_SKIP() << "validation layer not installed";
	}
}

TEST_F(VulkanAddressWindowFixture, SwapChainImagesHaveAddresses) {
	RHI::TextureHandle before = MakeTexture(*_device, 64, "Before");
	WindowDesc windowDesc;
	windowDesc.title = "VulkanAddressTest";
	windowDesc.clientSize = {320, 240};
	windowDesc.flags = WindowFlags::Hidden;
	Handle<Window> window = WindowSystem::Create(windowDesc);
	ASSERT_TRUE(window.IsValid());
	RHI::NativeSwapChainDesc swapDesc;
	swapDesc.window = window->GetNativeHandle();
	swapDesc.sizePx = window->GetClientSize();
	swapDesc.vsync = false;
	RHI::SwapChain* swapChain = _device->CreateSwapChainForWindow(swapDesc);
	ASSERT_NE(swapChain, nullptr);

	const bool reported = ReportsAddresses(*_device);
	AddressRange last;
	for (int round = 0; round < 2; ++round) {
		std::map<u32, AddressRange> images;
		for (int frame = 0; frame < 6; ++frame) {
			RHI::CommandList* cmd = _device->BeginFrame();
			const RHI::TextureHandle image = swapChain->AcquireNextImage();
			if (image.IsValid()) {
				images[image.index] = RangeOf(*_device, image);
				cmd->TransitionTexture(image, RHI::ResourceState::Present);
			}
			_device->EndFrame();
			swapChain->Present();
		}
		EXPECT_GE(images.size(), reported ? 2u : 1u) << round;
		Vector<AddressRange> others{{RangeOf(*_device, before)}, GetMemoryResource(MemTag::Graphics)};
		for (const auto& [index, range] : images) {
			EXPECT_EQ(range.size > 0, reported) << round << " " << index;
			if (range.size > 0) {
				EXPECT_GE(range.size, 320u * 240u * 4u) << round << " " << index;
				const str text = DescribeAddress(*_device, range.base, 1);
				EXPECT_TRUE(text.starts_with("swapchain image (" + SizeText(range) + ")")) << text;
			}
			for (const AddressRange& other : others) {
				EXPECT_FALSE(reported && Overlap(range, other)) << round << " " << index;
			}
			others.push_back(range);
		}
		last = others.back();
		swapChain->Recreate(window->GetClientSize(), false);
	}

	_device->DestroySwapChain(swapChain);
	_device->DestroyResource(before);
	if (reported) {
		ExpectDestroyed(*_device, last.base, "swapchain image (" + SizeText(last));
	}
	WindowSystem::RequestDestroy(window);
	WindowSystem::PumpEvents();
	if (!reported) {
		GTEST_SKIP() << NO_REPORTS;
	}
}
