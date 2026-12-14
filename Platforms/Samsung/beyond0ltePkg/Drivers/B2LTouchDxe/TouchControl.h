/* SPDX-License-Identifier: BSD-2-Clause */
/* Loader-to-touch-driver control ABI. The driver publishes this from its
 * BDS-time entry without touching hardware; the loader calls Initialize()
 * later, with its console active, to power the rails and probe sec_ts. */
#ifndef B2L_TOUCH_CONTROL_PROTOCOL_H
#define B2L_TOUCH_CONTROL_PROTOCOL_H

#include <Uefi.h>

#define B2L_TOUCH_CONTROL_REVISION 1

typedef struct _B2L_TOUCH_CONTROL_PROTOCOL B2L_TOUCH_CONTROL_PROTOCOL;

typedef
EFI_STATUS
(EFIAPI *B2L_TOUCH_CONTROL_INITIALIZE)(
  IN B2L_TOUCH_CONTROL_PROTOCOL *This
  );

struct _B2L_TOUCH_CONTROL_PROTOCOL {
  UINT32                        Revision;
  B2L_TOUCH_CONTROL_INITIALIZE  Initialize;
};

extern EFI_GUID gB2LTouchControlProtocolGuid;

#endif
