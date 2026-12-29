# Lumo Google Home bridge

A small server that lets Google Home control the ESP32 relay. Google calls this server over HTTPS, and it sends the same MQTT messages the board already uses (`home/esp32/relay1/set`, `home/esp32/relay1/state`, `home/esp32/status`).

## Files
- `server.js`: account linking (`/auth`, `/token`) and Google fulfillment (`/fulfillment`).
- `.env.example`: the variables the server needs. Set the real values in Railway, not in the repo.

## Run it locally
```
npm install
npm start
```

## Deploy on Railway
1. Push this folder to a GitHub repository.
2. In Railway, create a new project from that repository.
3. Under **Variables**, add every value from `.env.example`.
4. Under **Settings → Networking**, generate a public domain. Its HTTPS address is the **Base URL** you give Google.

## Google Home setup (summary)
1. In the Google Home Developer Console, create a project and add a **Cloud-to-cloud** integration.
2. Account linking: set the authorization URL to `https://<your-domain>/auth` and the token URL to `https://<your-domain>/token`. Copy the client ID and secret into Railway.
3. Fulfillment URL: `https://<your-domain>/fulfillment`.
4. Use test mode and link the account from the Google Home app. The switch appears as **Lumo Relay 1**.

## Limits
- Tokens are HMAC-signed with `OAUTH_CLIENT_SECRET` (or `TOKEN_SECRET` if set), so they survive Railway restarts and redeploys as long as the secret stays the same.
- Only one switch (`relay1`) is exposed. More relays can be added to `SYNC` and `EXECUTE` later.
