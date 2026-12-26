// Plays the start of a video just long enough to keep one picture from it.
// Nothing is shown or heard, and the file is only read.
#include <malloc.h>
#include <string.h>
#include <psp2/avplayer.h>
#include <psp2/sysmodule.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include "thumb.h"
#include "video.h"

#define WAIT_US (3 * 1000 * 1000) // give up after this long

static void *plain_alloc(void *arg, uint32_t alignment, uint32_t size) {
	(void)arg;
	return memalign(alignment, size);
}

static void plain_free(void *arg, void *ptr) {
	(void)arg;
	free(ptr);
}

// The video hardware writes pictures into graphics memory.
static void *frame_alloc(void *arg, uint32_t alignment, uint32_t size) {
	(void)arg;
	if (alignment < 0x40000) alignment = 0x40000;
	size = (size + alignment - 1) & ~(alignment - 1);
	void *base = NULL;
	SceUID block = sceKernelAllocMemBlock("vitasnap_video", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, size, NULL);
	if (block < 0 || sceKernelGetMemBlockBase(block, &base) < 0) return NULL;
	return base;
}

static void frame_free(void *arg, void *ptr) {
	(void)arg;
	SceUID block = sceKernelFindMemBlockByAddr(ptr, 0);
	if (block >= 0) sceKernelFreeMemBlock(block);
}

int video_thumb(const char *path, unsigned char **out, size_t *out_len) {
	static int loaded;
	if (!loaded) loaded = sceSysmoduleLoadModule(SCE_SYSMODULE_AVPLAYER) >= 0;
	if (!loaded) return 1;

	SceAvPlayerInitData init;
	memset(&init, 0, sizeof(init));
	init.memoryReplacement.allocate = plain_alloc;
	init.memoryReplacement.deallocate = plain_free;
	init.memoryReplacement.allocateTexture = frame_alloc;
	init.memoryReplacement.deallocateTexture = frame_free;
	init.basePriority = 0xA0;
	init.numOutputVideoFrameBuffers = 2;
	init.autoStart = SCE_TRUE;
	SceAvPlayerHandle player = sceAvPlayerInit(&init);
	// The handle is a memory address, so a working one can look negative.
	// Only nothing, or one of the player's own error numbers, means it failed.
	if (!player || ((unsigned)player & 0xFFFF0000u) == 0x806A0000u) return 2;
	if (sceAvPlayerAddSource(player, path) < 0) {
		sceAvPlayerClose(player);
		return 3;
	}

	int result = 4; // no picture arrived
	uint64_t start = sceKernelGetSystemTimeWide();
	while (result == 4 && sceKernelGetSystemTimeWide() - start < WAIT_US) {
		SceAvPlayerFrameInfo sound, frame;
		memset(&sound, 0, sizeof(sound));
		memset(&frame, 0, sizeof(frame));
		sceAvPlayerGetAudioData(player, &sound); // taken and dropped, so the video keeps going
		// Skip the first half second when we can: recordings often start on a black screen.
		if (sceAvPlayerGetVideoData(player, &frame) && frame.pData &&
		    (frame.timeStamp >= 500 || sceKernelGetSystemTimeWide() - start > WAIT_US / 2))
			result = thumb_from_nv12(frame.pData, (int)frame.details.video.width,
				(int)frame.details.video.height, out, out_len) ? 0 : 5;
		sceKernelDelayThread(5 * 1000);
	}
	sceAvPlayerStop(player);
	sceAvPlayerClose(player);
	return result;
}
