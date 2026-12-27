#pragma once

#include "connection.h"
#include "http.h"

/* GET: sends the SD card file named by the "path" parameter. */
void filesDownload(Connection* connection, const HttpRequest* request);

/* DELETE: removes the file or the empty folder named by "path". With
 * "recursive=1", also removes a folder with everything in it. */
void filesDelete(Connection* connection, const HttpRequest* request);

/* PUT: writes the body to "path" and creates missing folders. An existing file
 * is replaced only with "overwrite=1", and stays intact until the whole body
 * is on the SD card. */
void filesUpload(Connection* connection, const HttpRequest* request);
