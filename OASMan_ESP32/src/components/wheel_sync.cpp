#include "airSuspensionUtil.h"

static SemaphoreHandle_t wheelLockSem;
void setupWheelLockSem()
{
    wheelLockSem = xSemaphoreCreateMutex();
}

void wheelThreadLock()
{
    while (xSemaphoreTake(wheelLockSem, 1) != pdTRUE)
    {
        delay(1);
    }
}

void wheelThreadUnlock()
{
    xSemaphoreGive(wheelLockSem);
}

static int goalSyncClubSize = 0;
static int goalSyncWaiting = 0;
static int goalSyncGeneration = 0;

void goalSyncJoin()
{
    wheelThreadLock();
    goalSyncClubSize++;
    wheelThreadUnlock();
}

void goalSyncLeave()
{
    wheelThreadLock();
    if (goalSyncClubSize > 0)
    {
        goalSyncClubSize--;
    }
    if (goalSyncWaiting > 0 && (goalSyncClubSize == 0 || goalSyncWaiting >= goalSyncClubSize))
    {
        goalSyncWaiting = 0;
        goalSyncGeneration++;
    }
    wheelThreadUnlock();
}

void goalSyncBarrier(unsigned long timeoutMs)
{
    wheelThreadLock();
    const int gen = goalSyncGeneration;
    goalSyncWaiting++;
    if (goalSyncClubSize > 0 && goalSyncWaiting >= goalSyncClubSize)
    {
        goalSyncWaiting = 0;
        goalSyncGeneration++;
        wheelThreadUnlock();
        return;
    }
    wheelThreadUnlock();

    const unsigned long startMs = millis();
    for (;;)
    {
        wheelThreadLock();
        bool done = (goalSyncGeneration != gen);
        if (!done && goalSyncClubSize > 0 && goalSyncWaiting >= goalSyncClubSize)
        {
            goalSyncWaiting = 0;
            goalSyncGeneration++;
            done = true;
        }
        if (!done && goalSyncClubSize == 0)
        {
            goalSyncWaiting = 0;
            goalSyncGeneration++;
            done = true;
        }
        if (!done && (millis() - startMs) >= timeoutMs)
        {
            goalSyncWaiting = 0;
            goalSyncGeneration++;
            done = true;
        }
        wheelThreadUnlock();
        if (done)
        {
            return;
        }
        delay(1);
    }
}
