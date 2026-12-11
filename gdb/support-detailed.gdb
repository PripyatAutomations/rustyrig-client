# Sensitive: stack arguments and local variables can contain secrets.
set pagination off
set confirm off
set debuginfod enabled off
info threads
thread apply all bt full 32
detach
quit
