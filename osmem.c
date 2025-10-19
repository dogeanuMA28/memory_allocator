// SPDX-License-Identifier: BSD-3-Clause

#include <unistd.h>
#include <sys/mman.h>
#include <stdio.h>
#include <stdint.h>
#include <stddef.h>
#include <block_meta.h>
#include <string.h>

#define ALIGNMENT 8
#define ALIGN(size) (((size) + (ALIGNMENT-1)) & ~(ALIGNMENT-1))
#define MMAP_THRESHOLD (128 * 1024)
#define PAGE_SIZE (4*1028)
#define BRK_FAIL ((void *)-1)


struct block_meta *list_head;

struct block_meta *get_space(struct block_meta *last_block, size_t size)
{
	// if last block is free just expand it
	if (last_block && last_block->status == STATUS_FREE) {
		void *end = sbrk(ALIGN(size) - last_block->size);

		if (end == BRK_FAIL)
			return NULL;

		last_block->size = ALIGN(size);
		last_block->status = STATUS_ALLOC;
		return last_block;
	}

	// if it is not free or doent exist
	// get the end
	struct block_meta *block = sbrk(0);
	// move the end
	void *end = sbrk(ALIGN(size) + ALIGN(sizeof(struct block_meta)));

	if (end == BRK_FAIL)
		return NULL;

	// add in list
	// if the last block exists connect the blocks
	if (last_block) {
		last_block->next = block;
		block->prev = last_block;
	} else {
		block->prev = NULL;
	}

	block->size = ALIGN(size);
	block->status = STATUS_ALLOC;
	block->next = NULL;

	return block;
}

// find best fit block
struct block_meta *find_best_block(struct block_meta **last_block, size_t size)
{
	struct block_meta *curr = list_head;
	struct block_meta *best_fit = NULL;
	size_t min = MMAP_THRESHOLD;

	while (curr) {
		// if we found a fit block
		if (curr->status == STATUS_FREE && curr->size >= size && curr->size - size < min) {
			min = curr->size - size;
			best_fit = curr;
		}
		// keep where th elast one is
		*last_block = curr;
		// go to next block
		curr = curr->next;
	}

	return best_fit;
}

void split_block(struct block_meta *block, size_t size)
{
	if (block->size < (ALIGN(ALIGN(size) + ALIGN(sizeof(struct block_meta)) + 8)))
		return;

	size_t split_size = ALIGN(block->size - ALIGN(size) - ALIGN(sizeof(struct block_meta)));
	struct block_meta *split_block = (struct block_meta *)((char *)block
										+ ALIGN(ALIGN(sizeof(struct block_meta)) + ALIGN(size)));

	split_block->size = ALIGN(split_size);
	split_block->status = STATUS_FREE;
	split_block->next = block->next;
	split_block->prev = block;

	if (split_block->next)
		split_block->next->prev = split_block;

	block->size = ALIGN(size);
	block->next = split_block;
}

void merge_block(struct block_meta *block)
{
	while (block && block->status == STATUS_FREE && block->next && block->next->status == STATUS_FREE) {
		size_t merged_size = ALIGN(block->size + block->next->size + ALIGN(sizeof(struct block_meta)));

		block->size = merged_size;
		block->next = block->next->next;
	}
}

void *os_malloc(size_t size)
{
	// size 0 returns null
	if (size == 0)
		return NULL;

	// the block
	struct block_meta *block;
	// the size
	size_t full_size = ALIGN(ALIGN(size) + ALIGN(sizeof(struct block_meta)));

	// size requires mmap
	if (full_size >= MMAP_THRESHOLD) {
		void *map = mmap(0, full_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

		if (map == MAP_FAILED)
			return NULL;

		block = (struct block_meta *)map;

		block->size = ALIGN(size);
		block->next = NULL;
		block->prev = NULL;
		block->status = STATUS_MAPPED;

		return (void *)(block + 1);
	}
	// first reservation
	if (!list_head) {
		block = get_space(NULL, MMAP_THRESHOLD - ALIGN(sizeof(struct block_meta)));

		if (!block)
			return NULL;
		// blokc is the first element
		list_head = block;
		// split it
		split_block(block, size);

		return (void *)(block + 1);
	}
	// merge the blocks
	struct block_meta *curr = list_head;

	while (curr) {
		merge_block(curr);
		curr = curr->next;
	}

	struct block_meta *last = list_head;

	block = find_best_block(&last, ALIGN(size));

	if (!block) {
		block = get_space(last, ALIGN(size));

		if (!block)
			return NULL;
	}

	split_block(block, size);

	block->status = STATUS_ALLOC;

	return (void *)(block + 1);
}

void os_free(void *ptr)
{
	// empty location
	if (!ptr)
		return;
	// get the block
	struct block_meta *block = (struct block_meta *)(ptr - ALIGN(sizeof(struct block_meta)));
	// mmaped location
	if (block->status == STATUS_MAPPED) {
		munmap(ptr - ALIGN(sizeof(struct block_meta)), (ALIGN(block->size) + sizeof(struct block_meta)));
		return;
	}
	// deallocated
	block->status = STATUS_FREE;
}

void *os_calloc(size_t nmemb, size_t size)
{
	if (size * nmemb == 0)
		return NULL;

	// the block
	struct block_meta *block;
	// the size
	size_t full_size = ALIGN(ALIGN(size * nmemb) + ALIGN(sizeof(struct block_meta)));

	// size requires mmap
	if (full_size >= PAGE_SIZE) {
		void *map = mmap(0, full_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

		if (map == MAP_FAILED)
			return NULL;

		block = (struct block_meta *)map;

		block->size = ALIGN(size * nmemb);
		block->next = NULL;
		block->prev = NULL;
		block->status = STATUS_MAPPED;

		memset(block + 1, 0, full_size);
		return (void *)(block + 1);
	}

	// first reservation
	if (!list_head) {
		block = get_space(NULL, MMAP_THRESHOLD - ALIGN(sizeof(struct block_meta)));

		if (!block)
			return NULL;

		// blokc is the first element
		list_head = block;
		// split it
		split_block(block, size * nmemb);

		memset(block + 1, 0, ALIGN(size * nmemb));
		return (void *)(block + 1);
	}
	// merge the blocks
	struct block_meta *curr = list_head;

	while (curr) {
		merge_block(curr);
		curr = curr->next;
	}

	struct block_meta *last = list_head;

	block = find_best_block(&last, ALIGN(size * nmemb));

	if (!block) {
		block = get_space(last, ALIGN(size * nmemb));

		if (!block)
			return NULL;
	}

	split_block(block, size * nmemb);

	block->status = STATUS_ALLOC;
	memset(block + 1, 0, ALIGN(size * nmemb));
	return (void *)(block + 1);
}

int min(int a, int b)
{
	return (a < b) ? a : b;
}

void *os_realloc(void *ptr, size_t size)
{
	struct block_meta *block = (struct block_meta *)(ptr - ALIGN(sizeof(struct block_meta)));
	// size is zero
	if (size == 0) {
		os_free(ptr);
		return NULL;
	}
	// points to null
	if (!ptr) {
		ptr = os_malloc(size);
		return ptr;
	}
	// block not allocated
	if (block->status == STATUS_FREE)
		return NULL;

	// the sizes are the same
	if (block->size == ALIGN(size))
		return ptr;

	// mapped
	void *new_ptr = NULL;

	if (block->status == STATUS_MAPPED) {
		// get new ptr
		new_ptr = os_malloc(size);
		if (!new_ptr)
			return NULL;

		memcpy(new_ptr, ptr, min(block->size, ALIGN(size)));
		// free
		os_free(ptr);
		return new_ptr;
	}
	// if on the heap
	// and new size is bigger
	// split the block
	if (ALIGN(size) <= block->size) {
		split_block(block, size);
		return ptr;
	}
	// if the size is not
	// check if the next block is enough for the reallocation
	// this is necessary since if we just merge all the free blocks and the space is not enough
	// and we are at the end of the list
	// but inside the list there is a fit space
	// we will expand the heap for no reason
	if (block->next && block->next->status == STATUS_FREE
		&& (block->size + block->next->size + ALIGN(sizeof(struct block_meta))) >= size) {
		// merge the two blocks
		block->size = block->size + block->next->size + ALIGN(sizeof(struct block_meta));
		block->next = block->next->next;
		// split
		split_block(block, size);

		return ptr;
	}
	// // if we reached the end of the heap
	if (!block->next) {
		void *end = sbrk(ALIGN(size) - block->size);

		if (end == BRK_FAIL)
			return NULL;

		block->size = ALIGN(size);

		return ptr;
	}
	// if we didnt reach the end of the heap
	// and if the next block isnt enough for the reallocation
	// we use malloc to see if there are better options
	new_ptr = os_malloc(size);
	if (!new_ptr)
		return NULL;

	memcpy(new_ptr, ptr, block->size);
	os_free(ptr);
	return new_ptr;
}
