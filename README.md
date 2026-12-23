# PS5 Playtime Control

Experimental notification-only playtime monitor for local PS5 profiles. Version 0.3.3 targets firmware 13.20 and 14.23 with an already running, firmware-compatible ELF loader. Console validation is pending.

## Web interface (0.3.3)

Open `http://PS5-IP:8788/` using the console's private IPv4 address. By default the dashboard opens directly and anyone on the home LAN who can reach it can change limits and grant extra time. Use the listener only on a trusted LAN. HTTP is unencrypted.

Use the language selector to switch between Russian and German. The dashboard starts in German when the browser's preferred language is German and in Russian otherwise. The selector remembers your choice in that browser.

The web server reopens its TCP listener after a rest-mode pause or a socket error. If the network is not ready, it retries in the background. This recovery requires the existing loader to keep the payload process alive through rest mode.

To enable optional key protection, put a single 64-character hexadecimal key in `/data/ps5-playtime-control/web-key.txt` and restart the payload. You can reuse the key from version 0.2 by renaming `web-token.txt` to `web-key.txt`. To return to direct access, remove `web-key.txt` and restart. The key is entered only when protection is enabled.

Select a PS5 user by name in the dashboard. When the console's user service does not return a name, the user appears as a numbered entry. The game title comes from local PS5 or PS4 metadata. The Russian title is preferred when available, followed by the game's default title. The dashboard reports an unavailable title if the metadata cannot be read. Set seven limits, copy Monday to other days if desired, save without restarting, and see today's elapsed and remaining time refreshed every three seconds. Unsaved edits are preserved during refresh. Status reflects the current experimental game detection, not a guarantee of foreground gameplay. If the web server fails to bind, playtime monitoring continues.

Under **Продлить на сегодня**, choose **+15 мин**, **+30 мин**, **+60 мин**, or enter a custom number of minutes. A finite limit for today is required. When the limit has already expired, the new allowance starts from the time already played. Additional time is saved for the selected profile and local date, survives a restart on that date, and expires at midnight. The total increase to the day's limit is capped at 24 hours. Notifications follow the new limit.

## Manual configuration (optional)
On PS5 create /data/ps5-playtime-control/limits.txt. Each line contains a local user ID in hexadecimal followed by seven daily limits in minutes (Monday through Sunday). Example (replace ID):

    12345678 60 60 60 60 60 120 120

Use -1 for unlimited and 0 to notify immediately. Unlisted profiles are unaffected. The file is reread on each sample; replace it atomically when editing. User IDs are printed on changes and can be found in /data/ps5-playtime-control/status.txt. Optional timezone.txt contains a POSIX TZ rule on one line, e.g. CET-1CEST,M3.5.0,M10.5.0/3 for Germany. Otherwise uses runtime local time.

## Behavior
Native toast at 15, 5, 1 minutes remaining and once at limit. If starting inside multiple thresholds, show only the most urgent. Counters and notification flags stored separately for each local user and calendar date. Checkpoint every 30 seconds and on transitions; abrupt shutdown may lose up to 30 seconds. Monotonic sampling rejects long gaps. No work is needed while console is off: on next run the current date selects its own counter. Midnight boundary has at most one sampling interval of undercount. The web interface is embedded in the ELF; no additional web files are needed. The listener uses TCP 8788.

## Known limitations
The initial adapter uses foreground user and running big-app title ID (PPSA/CUSA). Running big-app status is not proof of visible gameplay, so the home screen with a game left running and local multiplayer/user switching can be misattributed. Validate this on your console before relying on the counter. The ELF requires a loader that can keep a normal background payload running and access the exported user/system services. If those services fail the monitor does not count. No kernel offsets, injections or privilege modifications.

## Build
Build and install the [pinned PS5 Payload SDK revision](https://github.com/ps5-payload-dev/sdk/tree/dfcd88c5b30c6afd60a8ee771e46fef23e6a6aa0), set PS5_PAYLOAD_SDK and run make. The manual GitHub Actions build installs this SDK automatically. Copy the resulting ps5-playtime-control.elf to your normal payload location and configure startup in your existing manager after testing.

## Files
Only /data/ps5-playtime-control is written. Weekly limits are stored in `limits.txt`, daily counters in `<profile>-<date>.state`, and daily extensions in `<profile>-<date>.extension`. State is saved using temporary file + fsync + rename. Delete an individual dated state file only if you intentionally want to reset that day's counter.

Sources for public homebrew APIs: ps5-payload-dev/sdk, ps5-payload-dev/elfldr, john-tornblom/ps5-payload-hbldr, Itemzflow.
