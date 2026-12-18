#pragma once

namespace mqttc {
bool online();
void begin();  // initialise the relay and start the transport worker
void loop();   // apply received commands and queue state snapshots
}
