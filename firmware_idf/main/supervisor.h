// Hardware watchdog over every task that matters (main loop, network, microphone): whichever of them stops
// responding for 15 s, the chip records what happened and restarts.
#pragma once

namespace Supervisor {
void begin();
void watchThisTask();        // from now on this task must call feedThisTask() at least every 15 s
void feedThisTask();         // no effect in a task that isn't watched
void releaseThisTask();      // before it stops on purpose
}
