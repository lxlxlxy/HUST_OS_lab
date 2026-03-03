#ifndef _PROC_H_
#define _PROC_H_

#include "riscv.h"

#define USER_HEAP_MAX_PAGES 128
#define USER_HEAP_MAX_BLOCKS 1024

typedef struct trapframe_t {
  // space to store context (all common registers)
  /* offset:0   */ riscv_regs regs;

  // process's "user kernel" stack
  /* offset:248 */ uint64 kernel_sp;
  // pointer to smode_trap_handler
  /* offset:256 */ uint64 kernel_trap;
  // saved user process counter
  /* offset:264 */ uint64 epc;

  // kernel page table. added @lab2_1
  /* offset:272 */ uint64 kernel_satp;
}trapframe;

typedef struct heap_page_t {
  uint64 va;
  uint64 pa;
  int in_use;
  int first_block;
} heap_page;

typedef struct heap_block_t {
  uint64 va;
  uint32 size;
  int in_use;
  int is_free;
  int page_idx;
  int prev;
  int next;
} heap_block;

// the extremely simple definition of process, used for begining labs of PKE
typedef struct process_t {
  // pointing to the stack used in trap handling.
  uint64 kstack;
  // user page table
  pagetable_t pagetable;
  // trapframe storing the context of a (User mode) process.
  trapframe* trapframe;
  // user heap allocator state
  uint64 heap_next_page;
  heap_page heap_pages[USER_HEAP_MAX_PAGES];
  heap_block heap_blocks[USER_HEAP_MAX_BLOCKS];
}process;

// switch to run user app
void switch_to(process*);

// initialize user heap metadata for a process
void process_heap_init(process* proc);

// current running process
extern process* current;

#endif
