# Twitch integration

Retro Roulette can create Channel Points rewards for each of its viewer effects and listen for them through Twitch EventSub WebSockets. The full list of effects, their prices, currencies and durations is in [viewer-interactions.md](viewer-interactions.md).

**Channel Points require an Affiliate or Partner channel.** Twitch answers `403 Forbidden` on every channel-points endpoint otherwise, and Retro Roulette will report it as such. Bits have no such requirement.

Resetting restarts the current roulette stage from the beginning without changing the stage or heart count. Rewind restores the current game to the closest captured state at or before the requested time. It is off by default: enable **Rewind** for the session in the 1337 Cheat & Testing Menu first. It then works on NES, SNES and Genesis hosts and needs an active native runner plus enough rewind history; Game Boy hosts do not support it.

Each redemption produces a launcher alert and an alert on the local OBS browser-source overlay. Both stop when Retro Roulette is closed: the overlay is told to clear itself, and the rewards are disabled on Twitch so a redemption cannot be paid for while nothing is running. See [Viewer Interactions](viewer-interactions.md) for what that means on stream. If the requested game action cannot be applied (for example, there is no active run, Rewind is not session-unlocked, or it is redeemed during a Game Boy game), the launcher asks Twitch to cancel the redemption so the Channel Points are refunded.

## Twitch app setup

1. Create a Twitch Developer Application and copy its Client ID. Retro Roulette does not need the Client Secret.
2. Register this exact OAuth redirect URL in the Twitch app settings:

   `http://localhost:43870/twitch-auth/`

3. In Retro Roulette, open **Settings → Twitch**, enter the Client ID, configure the reward rows, then choose **CONNECT & CREATE REWARDS**.
4. Authorize the broadcaster account in the browser. Retro Roulette requests two scopes:
   - `channel:manage:redemptions` — to create and manage its rewards and subscribe to their redemption events.
   - `bits:read` — to receive `channel.cheer`, which is how a Bits purchase is delivered. Without it Twitch refuses the cheer subscription with `403`, so any effect sold for Bits would silently never fire.

   If you connected before `bits:read` was requested, press **Disconnect** and connect again: the token is minted at authorization time and cannot gain a scope afterwards.
5. Add the displayed `http://127.0.0.1:43871/overlay` URL as an OBS Browser Source. Keep Retro Roulette running while streaming; the EventSub connection and local alert server are in-process.

The launcher creates or updates one reward per enabled effect: **Reset Game**, **Rewind**, **Skip This Game**, **Temporary Invincibility**, **Slow Motion**, **Controller Chaos**, **Pixelate Screen**, **Ink Splat**, and **Zoom and Shake**. Each row has its own title, price, currency (Channel Points or Bits where supported), and duration where the effect has one. Reward costs, titles, and durations are applied when the reward is created or updated. Bits purchases use the cheer grammar (`Cheer500 pixelate`); a cheer below the price applies nothing. OAuth access tokens are kept in memory only and are discarded when Retro Roulette exits or disconnects; the Client ID and selected costs are stored in application settings. Use **Disconnect** to close the EventSub connection.

The OAuth callback and OBS overlay servers bind only to localhost. The integration requires an internet connection to Twitch for OAuth, Helix API calls, and EventSub WebSockets. It does not send ROM contents or gameplay data to Twitch.

## Rewind

Rewind is **off by default** and is a session-only unlock. Open the **1337 Cheat & Testing Menu** (double-click the version badge, or press **Ctrl+Shift+I**, then enter the access code) and tick **Enable Rewind (NES, SNES & Genesis)**. It applies immediately, lasts until Retro Roulette exits, and is never written to settings. The default capture window is **20 seconds**, with four snapshots per second. The run panel’s **REWIND** button, the **L2** pad binding, and **F8** all rewind the current game. It requires a newly built host with Retro Roulette’s rewind TCP support; rebuild existing native games after updating the launcher. Game Boy hosts do not support rewind. A Twitch rewind redemption is refunded when rewind is locked or the running host cannot honor it.
