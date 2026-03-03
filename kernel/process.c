/*
 * Utility functions for process management. 
 *
 * Note: in Lab1, only one process (i.e., our user application) exists. Therefore, 
 * PKE OS at this stage will set "current" to the loaded user application, and also
 * switch to the old "current" process after trap handling.
 */

#include "riscv.h"
#include "strap.h"
#include "config.h"
#include "process.h"
#include "elf.h"
#include "string.h"

#include "spike_interface/spike_utils.h"
#include "spike_interface/spike_file.h"

//Two functions defined in kernel/usertrap.S
extern char smode_trap_vector[];
extern void return_to_user(trapframe*);

// current points to the currently running user-mode application.
process* current = NULL;

static int lookup_addr_line(process *proc, uint64 pc, addr_line *out) {
  if (!proc || !proc->line || proc->line_ind <= 0) return 0;

  int lo = 0;
  int hi = proc->line_ind - 1;
  int best = -1;
  while (lo <= hi) {
    int mid = lo + ((hi - lo) >> 1);
    if (proc->line[mid].addr <= pc) {
      best = mid;
      lo = mid + 1;
    } else {
      hi = mid - 1;
    }
  }

  if (best < 0) return 0;
  *out = proc->line[best];
  return 1;
}

static void append_text(char *dst, size_t dst_size, const char *src) {
  size_t len = strlen(dst);
  while (len + 1 < dst_size && *src) dst[len++] = *src++;
  dst[len] = '\0';
}

static void build_source_path(process *proc, uint64 file_idx, char *path, size_t path_size) {
  path[0] = '\0';
  if (!proc || file_idx >= 64 || !proc->file || !proc->file[file_idx].file) return;

  uint64 dir_idx = proc->file[file_idx].dir;
  if (proc->dir && dir_idx < 64 && proc->dir[dir_idx] && proc->dir[dir_idx][0] != '\0') {
    append_text(path, path_size, proc->dir[dir_idx]);
    append_text(path, path_size, "/");
  }
  append_text(path, path_size, proc->file[file_idx].file);
}

static int read_source_line(const char *path, uint64 line_no, char *out, size_t out_size) {
  if (!path || !out || out_size == 0 || line_no == 0) return 0;

  spike_file_t *f = spike_file_open(path, O_RDONLY, 0);
  if (IS_ERR_VALUE(f)) return 0;

  char buf[128];
  uint64 cur_line = 1;
  size_t out_len = 0;
  int found = 0;

  while (1) {
    ssize_t n = spike_file_read(f, buf, sizeof(buf));
    if (n <= 0) break;
    for (ssize_t i = 0; i < n; i++) {
      char c = buf[i];
      if (cur_line == line_no) {
        found = 1;
        if (c == '\n') {
          out[out_len] = '\0';
          spike_file_close(f);
          return 1;
        }
        if (c != '\r' && out_len + 1 < out_size) out[out_len++] = c;
      }
      if (c == '\n') {
        cur_line++;
        if (cur_line > line_no && found) {
          out[out_len] = '\0';
          spike_file_close(f);
          return 1;
        }
      }
    }
  }

  out[out_len] = '\0';
  spike_file_close(f);
  return found;
}

void print_user_runtime_error(uint64 fault_pc) {
  if (!current) return;

  addr_line hit;
  if (!lookup_addr_line(current, fault_pc, &hit)) return;

  char path[128];
  build_source_path(current, hit.file, path, sizeof(path));
  if (path[0] == '\0') return;

  sprint("Runtime error at %s:%ld\n", path, hit.line);

  char source[160];
  if (read_source_line(path, hit.line, source, sizeof(source))) {
    sprint("%s\n", source);
  }
}

//
// switch to a user-mode process
//
void switch_to(process* proc) {
  assert(proc);
  current = proc;

  // write the smode_trap_vector (64-bit func. address) defined in kernel/strap_vector.S
  // to the stvec privilege register, such that trap handler pointed by smode_trap_vector
  // will be triggered when an interrupt occurs in S mode.
  write_csr(stvec, (uint64)smode_trap_vector);

  // set up trapframe values (in process structure) that smode_trap_vector will need when
  // the process next re-enters the kernel.
  proc->trapframe->kernel_sp = proc->kstack;  // process's kernel stack
  proc->trapframe->kernel_trap = (uint64)smode_trap_handler;

  // SSTATUS_SPP and SSTATUS_SPIE are defined in kernel/riscv.h
  // set S Previous Privilege mode (the SSTATUS_SPP bit in sstatus register) to User mode.
  unsigned long x = read_csr(sstatus);
  x &= ~SSTATUS_SPP;  // clear SPP to 0 for user mode
  x |= SSTATUS_SPIE;  // enable interrupts in user mode

  // write x back to 'sstatus' register to enable interrupts, and sret destination mode.
  write_csr(sstatus, x);

  // set S Exception Program Counter (sepc register) to the elf entry pc.
  write_csr(sepc, proc->trapframe->epc);

  // return_to_user() is defined in kernel/strap_vector.S. switch to user mode with sret.
  return_to_user(proc->trapframe);
}
