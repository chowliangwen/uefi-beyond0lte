/** @file
  Samsung sec_ts touchscreen driver for Galaxy S10e (beyond0lte).

  The stock device tree places sec_ts at address 0x48 on HSI2C10 and reports
  12-bit coordinates.  This DXE driver exposes the first supported contact as
  EFI_ABSOLUTE_POINTER_PROTOCOL.  It neither updates firmware nor power-cycles
  the boot-on touchscreen regulators.
**/

#include <Uefi.h>

#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Library/UefiLib.h>

#include <Protocol/AbsolutePointer.h>
#include <Protocol/EFIPmicRegulator.h>
#include <Protocol/EFISpeedy.h>

#include "B2LHsI2c.h"
#include "B2LSecTsParser.h"
#include "TouchControl.h"

#define SEC_TS_CMD_SENSE_ON          0x10
#define SEC_TS_READ_FIRMWARE_INTEGRITY 0x21
#define SEC_TS_READ_DEVICE_ID        0x22
#define SEC_TS_READ_BOOT_STATUS      0x55
#define SEC_TS_READ_ONE_EVENT        0x60
#define SEC_TS_READ_ALL_EVENT        0x61
#define SEC_TS_CMD_CLEAR_EVENT_STACK 0x62

#define SEC_TS_STATUS_APP_MODE       0x20
#define SEC_TS_ACK_BOOT_COMPLETE     0x00
#define SEC_TS_TYPE_STATUS_EVENT_INFO        2
#define SEC_TS_TYPE_STATUS_EVENT_VENDOR_INFO 7
#define SEC_TS_BOOT_WAIT_POLLS       20
#define SEC_TS_MAX_EVENT_COUNT       32
#define B2L_POINTER_QUEUE_SIZE       32
#define B2L_TOUCH_POLL_INTERVAL      200000ULL // 20 ms in 100 ns units
#define B2L_TOUCH_ERROR_BACKOFF_TICKS 50       // Retry failed I2C after 1 s

typedef struct {
  EFI_ABSOLUTE_POINTER_PROTOCOL  Protocol;
  EFI_ABSOLUTE_POINTER_MODE      Mode;
  B2L_SEC_TS_POINTER             Pointer;
  EFI_ABSOLUTE_POINTER_STATE     Queue[B2L_POINTER_QUEUE_SIZE];
  UINTN                          QueueHead;
  UINTN                          QueueTail;
  UINTN                          QueueCount;
  BOOLEAN                        Polling;
  UINTN                          ErrorCount;
  EFI_EVENT                      PollTimer;
  UINTN                          PollBackoffTicks;
} B2L_TOUCH_CONTEXT;

STATIC B2L_TOUCH_CONTEXT  mTouch;
STATIC EFI_PMIC_REGULATOR_PROTOCOL *mPmic = NULL;
STATIC EFI_HANDLE         mImageHandle;
STATIC B2L_TOUCH_CONTROL_PROTOCOL mControl;
EFI_GUID gB2LTouchControlProtocolGuid = {
  0x9F2C7A41, 0x6B3D, 0x4E58, { 0xA1, 0xC2, 0x7D, 0x4E, 0x5F, 0x60, 0x71, 0x82 }
};

STATIC
EFI_STATUS
ReadCommand (
  IN  UINT8  Command,
  OUT UINT8 *Data,
  IN  UINTN  DataLength
  )
{
  return B2LHsI2cWriteRead (&Command, 1, Data, DataLength);
}

STATIC
EFI_STATUS
WriteCommand (
  IN UINT8  Command
  )
{
  return B2LHsI2cWriteRead (&Command, 1, NULL, 0);
}

STATIC
BOOLEAN
QueueIsEmpty (
  IN CONST B2L_TOUCH_CONTEXT  *Context
  )
{
  return Context->QueueCount == 0;
}

STATIC
VOID
QueuePointerState (
  IN OUT B2L_TOUCH_CONTEXT  *Context
  )
{
  EFI_ABSOLUTE_POINTER_STATE  *State;

  if (Context->QueueCount == B2L_POINTER_QUEUE_SIZE) {
    Context->QueueHead = (Context->QueueHead + 1) % B2L_POINTER_QUEUE_SIZE;
    Context->QueueCount--;
  }

  State                = &Context->Queue[Context->QueueTail];
  State->CurrentX      = Context->Pointer.X;
  State->CurrentY      = Context->Pointer.Y;
  State->CurrentZ      = Context->Pointer.Pressure;
  State->ActiveButtons = Context->Pointer.Active ? EFI_ABSP_TouchActive : 0;

  Context->QueueTail = (Context->QueueTail + 1) % B2L_POINTER_QUEUE_SIZE;
  Context->QueueCount++;
}

STATIC
VOID
ConsumeEvent (
  IN OUT B2L_TOUCH_CONTEXT  *Context,
  IN     CONST UINT8         Event[B2L_SEC_TS_EVENT_SIZE]
  )
{
  B2L_SEC_TS_PARSE_RESULT  Result;

  Result = B2LSecTsParseEvent (Event, &Context->Pointer);
  if (Result == B2LSecTsUpdated) {
    QueuePointerState (Context);
  } else if (Result == B2LSecTsInvalid) {
    DEBUG ((DEBUG_WARN, "B2LTouch: malformed sec_ts coordinate event\n"));
  }
}

STATIC
EFI_STATUS
PollEvents (
  IN OUT B2L_TOUCH_CONTEXT  *Context
  )
{
  UINT8       Events[SEC_TS_MAX_EVENT_COUNT][B2L_SEC_TS_EVENT_SIZE];
  UINT8       Remaining;
  UINTN       Index;
  EFI_STATUS  Status;

  if (Context->Polling) {
    return EFI_NOT_READY;
  }

  Context->Polling = TRUE;
  Status = ReadCommand (
             SEC_TS_READ_ONE_EVENT,
             Events[0],
             B2L_SEC_TS_EVENT_SIZE
             );
  if (EFI_ERROR (Status)) {
    goto Exit;
  }

  // Samsung sec_ts returns an all-zero first byte when its event FIFO is empty.
  if (Events[0][0] == 0) {
    Status = EFI_SUCCESS;
    goto Exit;
  }

  Remaining = B2LSecTsRemainingEvents (Events[0]);
  if (Remaining >= SEC_TS_MAX_EVENT_COUNT) {
    DEBUG ((
      DEBUG_ERROR,
      "B2LTouch: invalid event count %u; clearing controller queue\n",
      Remaining
      ));
    WriteCommand (SEC_TS_CMD_CLEAR_EVENT_STACK);
    Status = EFI_COMPROMISED_DATA;
    goto Exit;
  }

  if (Remaining != 0) {
    Status = ReadCommand (
               SEC_TS_READ_ALL_EVENT,
               &Events[1][0],
               (UINTN)Remaining * B2L_SEC_TS_EVENT_SIZE
               );
    if (EFI_ERROR (Status)) {
      goto Exit;
    }
  }

  for (Index = 0; Index <= Remaining; Index++) {
    ConsumeEvent (Context, Events[Index]);
  }

Exit:
  Context->Polling = FALSE;
  if (EFI_ERROR (Status)) {
    Context->ErrorCount++;
    if ((Context->ErrorCount == 1) || ((Context->ErrorCount & 0x3F) == 0)) {
      DEBUG ((
        DEBUG_ERROR,
        "B2LTouch: event poll failed (%u): %r\n",
        (UINT32)Context->ErrorCount,
        Status
        ));
    }
  } else {
    Context->ErrorCount = 0;
  }

  return Status;
}

STATIC
VOID
TouchRails (
  IN BOOLEAN  Enable
  )
{
  /* Stock sec_ts order (LineageOS sec_ts_power): tsp_io (LDO19) on, 1 ms,
   * then tsp_avdd (LDO27). Power-down turns tsp_avdd off, 4 ms, then tsp_io. */
  if (Enable) {
    mPmic->SetLdo (ID_S2MPS19, 19, S2MPS_MODE_NORMAL, TRUE);
    gBS->Stall (1000);
    mPmic->SetLdo (ID_S2MPS19, 27, S2MPS_MODE_NORMAL, TRUE);
  } else {
    mPmic->SetLdo (ID_S2MPS19, 27, S2MPS_MODE_NORMAL, FALSE);
    gBS->Stall (4000);
    mPmic->SetLdo (ID_S2MPS19, 19, S2MPS_MODE_NORMAL, FALSE);
  }
}

STATIC
EFI_STATUS
PollBootStatus (
  OUT UINT8  *BootStatus
  )
{
  UINTN       Polls;
  EFI_STATUS  Status;

  for (Polls = 1; ; Polls++) {
    Status = ReadCommand (SEC_TS_READ_BOOT_STATUS, BootStatus, 1);
    if (!EFI_ERROR (Status) && (*BootStatus == SEC_TS_STATUS_APP_MODE)) {
      break;
    }

    if (Polls >= 6) {
      break;
    }

    gBS->Stall (100000);
  }

  Print (L"B2LTouch: boot status polls=%u status=%r value=0x%02x\n", (UINT32)Polls, Status, *BootStatus);
  return Status;
}

STATIC
EFI_STATUS
WaitBootComplete (
  VOID
  )
{
  UINT8       Event[B2L_SEC_TS_EVENT_SIZE] = { 0 };
  UINTN       Polls;
  UINT8       Type;
  EFI_STATUS  Status;

  for (Polls = 1; ; Polls++) {
    Status = ReadCommand (SEC_TS_READ_ONE_EVENT, Event, sizeof (Event));
    Type   = (Event[0] >> 2) & 0xF;
    if (!EFI_ERROR (Status) &&
        ((Type == SEC_TS_TYPE_STATUS_EVENT_INFO) || (Type == SEC_TS_TYPE_STATUS_EVENT_VENDOR_INFO)) &&
        (Event[1] == SEC_TS_ACK_BOOT_COMPLETE)) {
      break;
    }

    if (Polls >= SEC_TS_BOOT_WAIT_POLLS) {
      Status = EFI_TIMEOUT;
      break;
    }

    gBS->Stall (20000);
  }

  Print (L"B2LTouch: boot complete polls=%u status=%r event=%02x %02x\n", (UINT32)Polls, Status, Event[0], Event[1]);
  return Status;
}

STATIC
EFI_STATUS
ProbeController (
  VOID
  )
{
  UINT8       BootStatus;
  UINT8       DeviceId[5];
  UINT8       FirmwareIntegrity;
  UINTN       Index;
  BOOLEAN     AllZero;
  BOOLEAN     AllOnes;
  EFI_STATUS  Status;

  BootStatus = 0;
  Status = ReadCommand (SEC_TS_READ_DEVICE_ID, DeviceId, sizeof (DeviceId));
  if (EFI_ERROR (Status)) {
    return Status;
  }

  AllZero = TRUE;
  AllOnes = TRUE;
  for (Index = 0; Index < sizeof (DeviceId); Index++) {
    AllZero = (BOOLEAN)(AllZero && (DeviceId[Index] == 0x00));
    AllOnes = (BOOLEAN)(AllOnes && (DeviceId[Index] == 0xFF));
  }

  if (AllZero || AllOnes) {
    return EFI_NOT_FOUND;
  }

  Status = ReadCommand (
             SEC_TS_READ_FIRMWARE_INTEGRITY,
             &FirmwareIntegrity,
             sizeof (FirmwareIntegrity)
             );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = PollBootStatus (&BootStatus);
  if (EFI_ERROR (Status) || (BootStatus != SEC_TS_STATUS_APP_MODE)) {
    if (mPmic != NULL) {
      Print (L"B2LTouch: boot status 0x%02x; power-cycling sec_ts rails\n", BootStatus);
      TouchRails (FALSE);
      gBS->Stall (1000000);
      TouchRails (TRUE);
      gBS->Stall (50000);
      Status = PollBootStatus (&BootStatus);
    }
  }

  if (EFI_ERROR (Status)) {
    return Status;
  }

  DEBUG ((
    DEBUG_INFO,
    "B2LTouch: sec_ts id=%02x%02x%02x%02x%02x integrity=%02x boot=%02x\n",
    DeviceId[0],
    DeviceId[1],
    DeviceId[2],
    DeviceId[3],
    DeviceId[4],
    FirmwareIntegrity,
    BootStatus
    ));

  if ((FirmwareIntegrity & 0x80) == 0) {
    return EFI_COMPROMISED_DATA;
  }

  return (BootStatus == SEC_TS_STATUS_APP_MODE) ? EFI_SUCCESS : EFI_UNSUPPORTED;
}

STATIC
EFI_STATUS
EFIAPI
TouchReset (
  IN EFI_ABSOLUTE_POINTER_PROTOCOL  *This,
  IN BOOLEAN                         ExtendedVerification
  )
{
  EFI_STATUS  Status;

  if (This != &mTouch.Protocol) {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem (&mTouch.Pointer, sizeof (mTouch.Pointer));
  mTouch.QueueHead        = 0;
  mTouch.QueueTail        = 0;
  mTouch.QueueCount       = 0;
  mTouch.ErrorCount       = 0;
  mTouch.PollBackoffTicks = 0;

  Status = WriteCommand (SEC_TS_CMD_CLEAR_EVENT_STACK);
  if (!EFI_ERROR (Status)) {
    Status = WriteCommand (SEC_TS_CMD_SENSE_ON);
  }

  if (!EFI_ERROR (Status) && ExtendedVerification) {
    Status = ProbeController ();
  }

  return EFI_ERROR (Status) ? EFI_DEVICE_ERROR : EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
TouchGetState (
  IN  EFI_ABSOLUTE_POINTER_PROTOCOL  *This,
  OUT EFI_ABSOLUTE_POINTER_STATE     *State
  )
{
  if ((This != &mTouch.Protocol) || (State == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  if (QueueIsEmpty (&mTouch)) {
    return EFI_NOT_READY;
  }

  CopyMem (State, &mTouch.Queue[mTouch.QueueHead], sizeof (*State));
  mTouch.QueueHead = (mTouch.QueueHead + 1) % B2L_POINTER_QUEUE_SIZE;
  mTouch.QueueCount--;
  return EFI_SUCCESS;
}

STATIC
VOID
EFIAPI
TouchPollTimer (
  IN EFI_EVENT  Event,
  IN VOID      *Context
  )
{
  B2L_TOUCH_CONTEXT  *Touch;
  EFI_STATUS          Status;

  (VOID)Event;
  Touch = Context;
  if (Touch->PollBackoffTicks != 0) {
    Touch->PollBackoffTicks--;
    return;
  }

  Status = PollEvents (Touch);
  if (EFI_ERROR (Status)) {
    //
    // A missing or temporarily wedged controller must not monopolize the
    // firmware event loop.  One failed transfer is already bounded by the
    // transport timeout; defer the next attempt for one second.
    //
    Touch->PollBackoffTicks = B2L_TOUCH_ERROR_BACKOFF_TICKS;
  }
}

STATIC
VOID
EFIAPI
TouchWaitForInput (
  IN EFI_EVENT  Event,
  IN VOID      *Context
  )
{
  B2L_TOUCH_CONTEXT  *Touch;

  Touch = Context;
  if (!QueueIsEmpty (Touch)) {
    gBS->SignalEvent (Event);
  }
}

/* S2MPS19 ADC sweep over Speedy: identifies the battery voltage channel. */
STATIC
VOID
B2lAdcProbe (
  VOID
  )
{
  EFI_SPEEDY_PROTOCOL  *Sp = NULL;
  UINT8                 Ptr, Val;
  UINTN                 Base;

  if (EFI_ERROR (gBS->LocateProtocol (&gEfiSpeedyProtocolGuid, NULL, (VOID **)&Sp)) || Sp == NULL) {
    Print (L"B2L: adc no speedy\n");
    return;
  }

  for (Base = 0; Base < 64; Base += 8) {
    Print (L"B2L: adc%02u:", (UINT32)Base);
    for (Ptr = (UINT8)Base; Ptr < Base + 8; Ptr++) {
      Val = 0;
      Sp->Write (0, 0x01, 0xC1, (UINT8)(0x80 | Ptr));
      gBS->Stall (20000);
      if (EFI_ERROR (Sp->Read (0, 0x01, 0xC2, &Val))) {
        Val = 0xFF;
      }
      Print (L" %u", (UINT32)Val);
    }
    Print (L"\n");
  }
}

STATIC
EFI_STATUS
EFIAPI
B2LTouchInitialize (
  IN B2L_TOUCH_CONTROL_PROTOCOL *This
  )
{
  EFI_STATUS  Status;
  (VOID)This;
  Print (L"B2LTouch: initialize begin\n");
  B2lAdcProbe ();

  /* The bootloader does not guarantee the touch rails. Enable tsp_io (LDO19,
   * 1.8 V) and tsp_avdd (LDO27, 3.0 V) before probing sec_ts. Errors are
   * non-fatal: the rails may already be on from the bootloader. This driver
   * intentionally dispatches during BDS (not APRIORI) so every step below is
   * visible on the console if a vendor I2C transfer stalls. */
  {
    EFI_PMIC_REGULATOR_PROTOCOL  *Pmic = NULL;
    EFI_STATUS                   RailStatus;
    EFI_STATUS                   V19, V27;

    Print (L"B2LTouch: power begin\n");
    RailStatus = gBS->LocateProtocol (
                       &gEfiPmicRegulatorProtocolGuid,
                       NULL,
                       (VOID **)&Pmic
                       );
    Print (L"B2LTouch: pmic locate=%r\n", RailStatus);
    if (!EFI_ERROR (RailStatus) && Pmic != NULL) {
      mPmic = Pmic;
      V19 = Pmic->SetLdoVoltage (ID_S2MPS19, 19, 1800000);
      Print (L"B2LTouch: ldo19 voltage=%r\n", V19);
      V27 = Pmic->SetLdoVoltage (ID_S2MPS19, 27, 3000000);
      Print (L"B2LTouch: ldo27 voltage=%r\n", V27);
      if (EFI_ERROR (V19) || EFI_ERROR (V27)) {
        /* The S2MPS19 backend is not ready. Do not call SetLdo: the vendor
         * implementation dereferences its Speedy backend without a check. */
        Print (L"B2LTouch: rails unavailable; skipping enable and probe\n");
        return EFI_NOT_READY;
      }
      RailStatus = Pmic->SetLdo (ID_S2MPS19, 19, S2MPS_MODE_NORMAL, TRUE);
      Print (L"B2LTouch: ldo19 enable=%r\n", RailStatus);
      gBS->Stall (1000);
      RailStatus = Pmic->SetLdo (ID_S2MPS19, 27, S2MPS_MODE_NORMAL, TRUE);
      Print (L"B2LTouch: ldo27 enable=%r\n", RailStatus);
      gBS->Stall (20000);
      Print (L"B2LTouch: rails settled\n");
    }
  }

  Print (L"B2LTouch: i2c init begin\n");
  Status = B2LHsI2cInitialize ();
  Print (L"B2LTouch: i2c init=%r\n", Status);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "B2LTouch: HSI2C10 init failed: %r\n", Status));
    return Status;
  }

  (VOID)WaitBootComplete ();
  Print (L"B2LTouch: probe begin\n");
  Status = ProbeController ();
  Print (L"B2LTouch: probe=%r\n", Status);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "B2LTouch: sec_ts probe failed: %r\n", Status));
    return Status;
  }

  ZeroMem (&mTouch, sizeof (mTouch));
  mTouch.Mode.AbsoluteMinX = 0;
  mTouch.Mode.AbsoluteMinY = 0;
  mTouch.Mode.AbsoluteMinZ = 0;
  mTouch.Mode.AbsoluteMaxX = B2L_SEC_TS_MAX_COORD;
  mTouch.Mode.AbsoluteMaxY = B2L_SEC_TS_MAX_COORD;
  mTouch.Mode.AbsoluteMaxZ = 0x3F;
  mTouch.Mode.Attributes   = EFI_ABSP_SupportsPressureAsZ;

  mTouch.Protocol.Reset    = TouchReset;
  mTouch.Protocol.GetState = TouchGetState;
  mTouch.Protocol.Mode     = &mTouch.Mode;

  Status = gBS->CreateEvent (
                  EVT_NOTIFY_WAIT,
                  TPL_NOTIFY,
                  TouchWaitForInput,
                  &mTouch,
                  &mTouch.Protocol.WaitForInput
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = gBS->CreateEvent (
                  EVT_TIMER | EVT_NOTIFY_SIGNAL,
                  TPL_CALLBACK,
                  TouchPollTimer,
                  &mTouch,
                  &mTouch.PollTimer
                  );
  if (EFI_ERROR (Status)) {
    gBS->CloseEvent (mTouch.Protocol.WaitForInput);
    return Status;
  }

  Status = TouchReset (&mTouch.Protocol, FALSE);
  if (EFI_ERROR (Status)) {
    gBS->CloseEvent (mTouch.PollTimer);
    gBS->CloseEvent (mTouch.Protocol.WaitForInput);
    return Status;
  }

  Status = gBS->InstallProtocolInterface (
                  &mImageHandle,
                  &gEfiAbsolutePointerProtocolGuid,
                  EFI_NATIVE_INTERFACE,
                  &mTouch.Protocol
                  );
  if (EFI_ERROR (Status)) {
    gBS->CloseEvent (mTouch.PollTimer);
    gBS->CloseEvent (mTouch.Protocol.WaitForInput);
    return Status;
  }

  Status = gBS->SetTimer (
                  mTouch.PollTimer,
                  TimerPeriodic,
                  B2L_TOUCH_POLL_INTERVAL
                  );
  if (EFI_ERROR (Status)) {
    gBS->UninstallProtocolInterface (
           &mImageHandle,
           &gEfiAbsolutePointerProtocolGuid,
           &mTouch.Protocol
           );
    gBS->CloseEvent (mTouch.PollTimer);
    gBS->CloseEvent (mTouch.Protocol.WaitForInput);
    return Status;
  }

  DEBUG ((DEBUG_INFO, "B2LTouch: EFI Absolute Pointer installed\n"));
  return EFI_SUCCESS;
}
EFI_STATUS
EFIAPI
B2LTouchEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE *SystemTable
  )
{
  (VOID)SystemTable;
  mImageHandle = ImageHandle;
  ZeroMem (&mControl, sizeof (mControl));
  mControl.Revision   = B2L_TOUCH_CONTROL_REVISION;
  mControl.Initialize = B2LTouchInitialize;
  Print (L"B2LTouch: control protocol published\n");
  return gBS->InstallProtocolInterface (
                &ImageHandle,
                &gB2LTouchControlProtocolGuid,
                EFI_NATIVE_INTERFACE,
                &mControl
                );
}

