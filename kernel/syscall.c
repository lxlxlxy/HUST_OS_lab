/*
 * contains the implementation of all syscalls.
 */

#include <stdint.h>
#include <errno.h>

#include "util/types.h"
#include "syscall.h"
#include "string.h"
#include "process.h"
#include "util/functions.h"
#include "pmm.h"
#include "vmm.h"
#include "spike_interface/spike_utils.h"

#define HEAP_ALIGN 8

static uint64 heap_align_up(uint64 n) {
  return (n + HEAP_ALIGN - 1) & ~(HEAP_ALIGN - 1);
}

static int heap_alloc_page_slot(process *proc) {
  for (int i = 0; i < USER_HEAP_MAX_PAGES; i++) {
    if (!proc->heap_pages[i].in_use) return i;
  }
  return -1;
}

static int heap_alloc_block_slot(process *proc) {
  for (int i = 0; i < USER_HEAP_MAX_BLOCKS; i++) {
    if (!proc->heap_blocks[i].in_use) return i;
  }
  return -1;
}

static void heap_release_block_slot(process *proc, int block_idx) {
  proc->heap_blocks[block_idx].va = 0;
  proc->heap_blocks[block_idx].size = 0;
  proc->heap_blocks[block_idx].in_use = 0;
  proc->heap_blocks[block_idx].is_free = 0;
  proc->heap_blocks[block_idx].page_idx = -1;
  proc->heap_blocks[block_idx].prev = -1;
  proc->heap_blocks[block_idx].next = -1;
}

static int heap_find_free_fit_block(process *proc, uint64 size) {
  int best = -1;
  for (int i = 0; i < USER_HEAP_MAX_BLOCKS; i++) {
    if (!proc->heap_blocks[i].in_use || !proc->heap_blocks[i].is_free) continue;
    if (proc->heap_blocks[i].size < size) continue;
    if (best == -1 || proc->heap_blocks[i].va < proc->heap_blocks[best].va) best = i;
  }
  return best;
}

static int heap_find_free_block_ending_at(process *proc, uint64 end_va) {
  for (int i = 0; i < USER_HEAP_MAX_BLOCKS; i++) {
    if (!proc->heap_blocks[i].in_use || !proc->heap_blocks[i].is_free) continue;
    if (proc->heap_blocks[i].va + proc->heap_blocks[i].size == end_va) return i;
  }
  return -1;
}

static int heap_find_block_at_va(process *proc, uint64 va) {
  for (int i = 0; i < USER_HEAP_MAX_BLOCKS; i++) {
    if (proc->heap_blocks[i].in_use && proc->heap_blocks[i].va == va) return i;
  }
  return -1;
}

static int heap_add_one_page(process *proc) {
  int page_idx = heap_alloc_page_slot(proc);
  if (page_idx < 0) return -1;

  void *pa = alloc_page();
  if (pa == 0) return -1;

  uint64 va = proc->heap_next_page;
  proc->heap_next_page += PGSIZE;
  user_vm_map((pagetable_t)proc->pagetable, va, PGSIZE, (uint64)pa,
              prot_to_type(PROT_WRITE | PROT_READ, 1));

  proc->heap_pages[page_idx].va = va;
  proc->heap_pages[page_idx].pa = (uint64)pa;
  proc->heap_pages[page_idx].in_use = 1;
  proc->heap_pages[page_idx].first_block = -1;

  int tail_free_idx = heap_find_free_block_ending_at(proc, va);
  if (tail_free_idx >= 0) {
    proc->heap_blocks[tail_free_idx].size += PGSIZE;
    return tail_free_idx;
  }

  int block_idx = heap_alloc_block_slot(proc);
  if (block_idx < 0) return -1;
  proc->heap_blocks[block_idx].va = va;
  proc->heap_blocks[block_idx].size = PGSIZE;
  proc->heap_blocks[block_idx].in_use = 1;
  proc->heap_blocks[block_idx].is_free = 1;
  proc->heap_blocks[block_idx].page_idx = page_idx;
  proc->heap_blocks[block_idx].prev = -1;
  proc->heap_blocks[block_idx].next = -1;
  return block_idx;
}

static uint64 heap_alloc_from_block(process *proc, int block_idx, uint64 size) {
  heap_block *blk = &proc->heap_blocks[block_idx];
  uint64 remain = blk->size - size;

  if (remain >= HEAP_ALIGN) {
    int new_idx = heap_alloc_block_slot(proc);
    if (new_idx >= 0) {
      heap_block *new_blk = &proc->heap_blocks[new_idx];
      new_blk->va = blk->va + size;
      new_blk->size = (uint32)remain;
      new_blk->in_use = 1;
      new_blk->is_free = 1;
      new_blk->page_idx = -1;
      new_blk->prev = -1;
      new_blk->next = -1;
      blk->size = (uint32)size;
    }
  }

  blk->is_free = 0;
  return blk->va;
}

static int heap_merge_with_next(process *proc, int block_idx) {
  heap_block *blk = &proc->heap_blocks[block_idx];
  int next_idx = heap_find_block_at_va(proc, blk->va + blk->size);
  if (next_idx < 0) return block_idx;
  heap_block *next_blk = &proc->heap_blocks[next_idx];

  if (!blk->is_free || !next_blk->is_free) return block_idx;
  blk->size += next_blk->size;
  heap_release_block_slot(proc, next_idx);
  return block_idx;
}

static int heap_merge_with_prev(process *proc, int block_idx) {
  heap_block *blk = &proc->heap_blocks[block_idx];
  for (int i = 0; i < USER_HEAP_MAX_BLOCKS; i++) {
    if (!proc->heap_blocks[i].in_use || !proc->heap_blocks[i].is_free) continue;
    if (proc->heap_blocks[i].va + proc->heap_blocks[i].size == blk->va) {
      proc->heap_blocks[i].size += blk->size;
      heap_release_block_slot(proc, block_idx);
      return i;
    }
  }
  return block_idx;
}

static int heap_find_used_block_by_va(process *proc, uint64 va) {
  for (int i = 0; i < USER_HEAP_MAX_BLOCKS; i++) {
    if (proc->heap_blocks[i].in_use && !proc->heap_blocks[i].is_free && proc->heap_blocks[i].va == va) {
      return i;
    }
  }
  return -1;
}

//
// implement the SYS_user_print syscall
//
ssize_t sys_user_print(const char* buf, size_t n) {
  // buf is now an address in user space of the given app's user stack,
  // so we have to transfer it into phisical address (kernel is running in direct mapping).
  assert( current );
  char* pa = (char*)user_va_to_pa((pagetable_t)(current->pagetable), (void*)buf);
  sprint(pa);
  return 0;
}

//
// implement the SYS_user_exit syscall
//
ssize_t sys_user_exit(uint64 code) {
  sprint("User exit with code:%d.\n", code);
  // in lab1, PKE considers only one app (one process). 
  // therefore, shutdown the system when the app calls exit()
  shutdown(code);
}

//
// maybe, the simplest implementation of malloc in the world ... added @lab2_2
//
uint64 sys_user_allocate_page(uint64 size) {
  if (!current || size == 0) return 0;
  size = heap_align_up(size);

  int blk_idx = heap_find_free_fit_block(current, size);
  while (blk_idx < 0) {
    if (heap_add_one_page(current) < 0) return 0;
    blk_idx = heap_find_free_fit_block(current, size);
  }

  return heap_alloc_from_block(current, blk_idx, size);
}

//
// reclaim a page, indicated by "va". added @lab2_2
//
uint64 sys_user_free_page(uint64 va) {
  if (!current || va == 0) return 0;

  int blk_idx = heap_find_used_block_by_va(current, va);
  if (blk_idx < 0) return 0;

  current->heap_blocks[blk_idx].is_free = 1;
  blk_idx = heap_merge_with_next(current, blk_idx);
  blk_idx = heap_merge_with_prev(current, blk_idx);
  blk_idx = heap_merge_with_next(current, blk_idx);

  return 0;
}

//
// [a0]: the syscall number; [a1] ... [a7]: arguments to the syscalls.
// returns the code of success, (e.g., 0 means success, fail for otherwise)
//
long do_syscall(long a0, long a1, long a2, long a3, long a4, long a5, long a6, long a7) {
  switch (a0) {
    case SYS_user_print:
      return sys_user_print((const char*)a1, a2);
    case SYS_user_exit:
      return sys_user_exit(a1);
    // added @lab2_2
    case SYS_user_allocate_page:
      return sys_user_allocate_page(a1);
    case SYS_user_free_page:
      return sys_user_free_page(a1);
    default:
      panic("Unknown syscall %ld \n", a0);
  }
}
