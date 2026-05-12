#pragma once

// Runs the server loop. Returns 0 on clean exit, non-zero on error.
int server_run(unsigned short port, const char *doc_root);

