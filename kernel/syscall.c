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
#include "elf.h"
#include "spike_interface/spike_utils.h"
extern elf_ctx g_elfloader;
//
// implement the SYS_user_print syscall
//
ssize_t sys_user_print(const char* buf, size_t n) {
  sprint(buf);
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
int backtrace_symbol(uint64 ra) {
    uint64 closest_func = 0;
    int idx = -1;
    
    for (int i = 0; i < g_elfloader.syms_count; ++i) {
        
        if (g_elfloader.syms[i].st_info == STT_FUNC && 
            g_elfloader.syms[i].st_value <= ra) {
            
            
            if (g_elfloader.syms[i].st_value > closest_func) {
                closest_func = g_elfloader.syms[i].st_value;
                idx = i;
            }
        }
    }
    
    return idx;
}
ssize_t sys_user_backtrace(int64 depth) {
   
    uint64 user_sp = current->trapframe->regs.sp;
    
    
    uint64 start_addr = user_sp + 24;  
    
    int64 actual_depth = 0;
    
    
    for (uint64 p = start_addr; actual_depth < depth; p += 8) { 
        
        if (p > user_sp + 512) {  
            break;
        }
        
        uint64 ra = *(uint64*)p;
        
        
        if (ra == 0 || ra < 0x1000) {
            continue;
        }
        
        
        int symbol_idx = backtrace_symbol(ra);
        if (symbol_idx == -1) {
            continue;
        }
        
        char* func_name = &g_elfloader.strtb[g_elfloader.syms[symbol_idx].st_name];
        if (func_name[0] == 'f' && 
            (func_name[1] >= '1' && func_name[1] <= '8') && 
            func_name[2] == '\0') {
            sprint("%s\n", func_name);
            actual_depth++;
        } else if (func_name[0] == 'm' && func_name[1] == 'a' && 
                   func_name[2] == 'i' && func_name[3] == 'n' && 
                   func_name[4] == '\0') {
            
            sprint("%s\n", func_name);
            actual_depth++;
        }
        
        
        if (actual_depth >= depth) {
            break;
        }
    }
    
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
    case SYS_user_backtrace:
      return sys_user_backtrace(a1);
    default:
      panic("Unknown syscall %ld \n", a0);
  }
}
