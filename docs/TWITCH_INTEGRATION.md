# Twitch integration

Retro Roulette can create two Channel Points rewards and listen for redemptions through Twitch EventSub WebSockets:

- **Retro Roulette: Reset Game** restarts the current roulette stage from the beginning without changing the stage or heart count.
- **Retro Roulette: Rewind** restores the current NES game to the closest captured state at or before the configured rewind time. It needs an active native NES runner and enough rewind history. SNES hosts do not expose this control yet.

Each redemption produces a launcher alert and an alert on the local OBS browser-source overlay. If the requested game action cannot be applied (for example, there is no active run, or Rewind is redeemed during an SNES game), the launcher asks Twitch to cancel the redemption so the Channel Points are refunded.

## Twitch app setup

1. Create a Twitch Developer Application and copy its Client ID. Retro Roulette does not need the Client Secret.
2. Register this exact OAuth redirect URL in the Twitch app settings:

   `http://localhost:43870/twitch-auth/`

3. In Retro Roulette, open **General Settings → Twitch**, enter the Client ID, set the reward costs, then choose **Connect & Create Rewards**.
4. Authorize the broadcaster account in the browser. Retro Roulette requests `channel:manage:redemptions` to create/manage its rewards and subscribe to their redemption events.
5. Add the displayed `http://127.0.0.1:43871/overlay` URL as an OBS Browser Source. Keep Retro Roulette running while streaming; the EventSub connection and local alert server are in-process.

The launcher reuses matching rewards named **Retro Roulette: Reset Game** and **Retro Roulette: Rewind** where available; otherwise it creates them. Reward costs are applied when a reward is created. OAuth access tokens are kept in memory only and are discarded when Retro Roulette exits or disconnects; the Client ID and selected costs are stored in application settings. Use **Disconnect** to close the EventSub connection.

The OAuth callback and OBS overlay servers bind only to localhost. The integration requires an internet connection to Twitch for OAuth, Helix API calls, and EventSub WebSockets. It does not send ROM contents or gameplay data to Twitch.

## Rewind setting

**General Settings → Gameplay** provides an enable checkbox, a slider from **1 to 60 seconds**, and a synchronized numeric value box. Four snapshots per second are configured for the NES native host. The chosen window applies the next time an NES game starts. It requires a newly built NES host with Retro Roulette's rewind TCP support; rebuild existing native games after updating the launcher. Rewind currently does not work for SNES games.
