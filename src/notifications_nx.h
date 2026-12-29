#pragma once

/* Ends this plugin's cards and waits until the library has given back the memory
 * that it borrows to draw them. Gives up after about two seconds. A capture needs
 * the same memory. Call it from the thread that calls platformNotify. */
void notificationsClear(void);

/* Call before pluginServiceStop. */
void notificationsExit(void);
