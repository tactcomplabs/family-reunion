/*
 * Copyright (C) 2026 Tactical Computing Laboratories, LLC
 * All Rights Reserved
 * contact@tactcomplabs.com
 *
 * See LICENSE.txt in the top level directory for licensing details
 *
 * smu-dual-boot (SEP side): idle; the boot handshake is driven by the SMC.
 */
extern int printf(const char *format, ...);

int main(void)
{
    printf("PASS: SMU dual-chiplet-boot test (SEP side)\n");
    return 0;
}
