// Background threads for anything that waits on the network. A job runs on a worker; what it returns to do with the
// result runs later on the drawing thread (from Pump).
#pragma once
#include <functional>

namespace work {

typedef std::function<void()> Done;

// lane 0: Plex calls, one at a time. lane 1: pictures.
void Start();
void Post(int lane, const std::function<Done(int worker)> &job);
void Pump(int limit);
// Forgets queued picture jobs (other server or profile).
void DropPictures();

} // namespace work
