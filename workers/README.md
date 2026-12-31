# workers/

Async consumers: payout execution, reconciliation, settlement scheduler,
safeguarding checks, webhook delivery. Built from Phase 4 onward; the
`SchedulerPlugin` skeleton arrives with Phase 6. Sources are collected by
`aux_source_directory(workers)` in the top-level `CMakeLists.txt`.
