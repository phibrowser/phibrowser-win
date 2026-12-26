#include "client/phi_data_core_ui_mailbox.h"
#include <thread>
#include <cassert>
#include <vector>
#include <cstdio>
int main(){
  std::vector<int> seen;int wakes=0;
  phi_client::data_core::UiMailbox queue([&]{++wakes;});
  std::thread producer([&]{for(int n=0;n<100;++n)assert(queue.Post([&,n]{seen.push_back(n);}));});producer.join();
  assert(seen.empty() && wakes==100);queue.Drain();assert(seen.size()==100);
  for(int n=0;n<100;++n)assert(seen[n]==n);
  assert(queue.Post([&]{seen.push_back(100);queue.Post([&]{seen.push_back(101);});}));queue.Drain();assert(seen.size()==102 && seen.back()==101);
  assert(queue.Post([&]{queue.Close();}));assert(queue.Post([&]{assert(false);}));queue.Drain();
  assert(!queue.Post([&]{assert(false);}));queue.Drain();
  std::puts("PASS FIFO worker-to-UI mailbox, deferred execution, nested dispatch and retirement cancellation");
}
