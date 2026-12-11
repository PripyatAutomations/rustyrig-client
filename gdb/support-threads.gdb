# One-shot noninteractive support snapshot. No locals or argument values.
set pagination off
set confirm off
set debuginfod enabled off
set print frame-arguments none
set print elements 0
info threads
thread apply all bt 32
detach
quit
