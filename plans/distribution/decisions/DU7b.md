# DU7b — Decisions

Decisions of phase [DU7b](../phase-du7b.md), taken with the user. Append only.

| Id | Date | Area | Decision |
|---|---|---|---|
| D-DU7b-1 | 2027-01-02 | Images | **A blank STM32 needs its image named,** because its loader says which chip it is and not which board. The message lists the images for that chip. The same rule holds for both chips. A board that has firmware of DriveLink keeps its image. Chosen over `stm32h723` as the default for a blank H723. |
| D-DU7b-2 | 2027-01-02 | USB driver | **The driver step runs within `--yes`, and as a command of its own.** `recover` and `install` do it when the board needs it, and the plan says so before. `firmware driver` does only that step, also from an administrator's terminal. Chosen over the command alone, which would leave an H723 waiting in its loader. Refines D-18. |
| D-DU7b-3 | 2027-01-02 | Hardware | **DU7b ends with a short run on both bare boards,** because CI can run neither the driver step nor a real ROM loader. Narrows D-25 for this phase. Chosen over deferring it to DU12, and over a Part 2. |
| D-DU7b-4 | 2027-01-02 | CLI | A plan without `--yes` reads a board that is in DFU, because that resets nothing. D-DU6-2 is about the reset. Accepted with the plan. |
| D-DU7b-5 | 2027-01-02 | CLI | `--port dfu` stands for the only board in DFU. With several, the serial has to be named. Accepted with the plan. |
| D-DU7b-6 | 2027-01-02 | USB driver | On Windows `drivelink-cli` is the program that gets administrator rights, also for the app, and it does only the driver step for the one board with that serial. Accepted with the plan. |
| D-DU7b-7 | 2027-01-02 | Images | **`recover --port` takes `--image` with `--file`,** which makes another board of the same chip possible from a file: an F411 from SPI to I2C. The library refuses a file that doesn't have the named image, and a file alone stays refused for another board. It holds for an ESP32-S3 too. From the bench run. Chosen over waiting for published STM32 images. |
