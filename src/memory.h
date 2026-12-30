#pragma once

#include "connection.h"
#include "http.h"

void memoryInfoHandle(Connection* connection, const HttpRequest* request);
void memoryReadHandle(Connection* connection, const HttpRequest* request);
void fsHeapInfoHandle(Connection* connection, const HttpRequest* request);
void fsHeapReadHandle(Connection* connection, const HttpRequest* request);
