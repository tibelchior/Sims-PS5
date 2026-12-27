#ifndef SIMS_GUESTMEM_H
#define SIMS_GUESTMEM_H
#include <stdint.h>
uint8_t *ps5_guest_reserve(void);                 /* the 4 GiB window, nothing backed */
int ps5_guest_commit(uint32_t addr, uint64_t len); /* back a range with zeroed memory; 0 = ok */
void ps5_guest_zero(uint32_t addr, uint64_t len);
void ps5_guest_forget(uint32_t addr, uint64_t len);
int ps5_guest_fault(uint32_t addr);
unsigned ps5_guest_backed_mib(void);
#endif
