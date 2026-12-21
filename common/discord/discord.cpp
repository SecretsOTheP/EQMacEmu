#include <cereal/archives/json.hpp>
#include <cereal/archives/binary.hpp>
#include "discord.h"
#include "../http/httplib.h"
#include "../json/json.h"
#include "../strings.h"
#include "../eqemu_logsys.h"
#include "../events/player_event_logs.h"

constexpr int MAX_RETRIES = 10;

bool Discord::SendWebhookMessage(const std::string& message, const std::string& webhook_url)
{
    // validate
    if (!ValidateWebhookUrl(webhook_url)) {
        return false;
    }

    // split
    auto s = Strings::Split(webhook_url, '/');

    // url
    std::string base_url = fmt::format("{}//{}", s[0], s[2]);
    std::string endpoint = Strings::Replace(webhook_url, base_url, "");

    // client
    try {
        httplib::Client cli(base_url);
        cli.set_connection_timeout(0, 15000000); // 15 sec
        cli.set_read_timeout(15, 0); // 15 seconds
        cli.set_write_timeout(15, 0); // 15 seconds

        // payload
        Json::Value p;
		Json::Value obj(Json::objectValue);
		Json::Value jsonArray(Json::arrayValue);
		std::vector<std::string> allowed_mentions;
        p["content"] = message;
		obj["parse"] = jsonArray;
		obj["users"] = jsonArray;
		obj["roles"] = jsonArray;
		obj["replied_user"] = false;
		p["allowed_mentions"] = obj;
        std::stringstream payload;
        payload << p;

        for (int attempt = 0; attempt <= MAX_RETRIES; ++attempt) {
            auto response = cli.Post(endpoint, payload.str(), "application/json");
            if (!response) {
                LogDiscord("Discord webhook request ended without a response.");
                return false;
            }
            if (response->status == 200 || response->status == 204) {
                return true;
            }
            if (response->status != 429) {
                LogError("[Discord Client] Code [{}] Error [{}]", response->status, response->body);
                return false;
            }
            if (attempt == MAX_RETRIES) {
                LogDiscord("Retries exceeded for a Discord webhook message.");
                return false;
            }

            // Discord sends retry_after in seconds, which may be fractional.
            auto retry_delay = std::chrono::milliseconds(1500);
            if (!response->body.empty()) {
                std::stringstream body(response->body);
                Json::Value details;
                try {
                    body >> details;
                    if (details["retry_after"].isNumeric()) {
                        retry_delay = std::chrono::milliseconds(
                            static_cast<int64_t>(details["retry_after"].asDouble() * 1000) + 500);
                    }
                }
                catch (const std::exception& ex) {
                    LogDiscord("Could not parse Discord rate limit response: {}", ex.what());
                }
            }
            std::this_thread::sleep_for(retry_delay);
        }
    }
    catch (std::exception const& ex) {
        LogInfo("Client creation failure [{}]", ex.what());
        return false;
    }
    return false;
}

void Discord::SendPlayerEventMessage(
	const PlayerEvent::PlayerEventContainer &e,
	const std::string &webhook_url
)
{
	if (!ValidateWebhookUrl(webhook_url)) {
		return;
	}

	auto s = Strings::Split(webhook_url, '/');

	// url
	std::string base_url = fmt::format("{}//{}", s[0], s[2]);
	std::string endpoint = Strings::Replace(webhook_url, base_url, "");

	// client
	httplib::Client cli(base_url);
	cli.set_connection_timeout(0, 15000000); // 15 sec
	cli.set_read_timeout(15, 0); // 15 seconds
	cli.set_write_timeout(15, 0); // 15 seconds
	httplib::Headers headers = {
		{"Content-Type", "application/json"}
	};

	std::string payload = PlayerEventLogs::GetDiscordPayloadFromEvent(e);
	if (payload.empty()) {
		return;
	}

	bool retry = true;
	int  retries = 0;
	int  retry_timer = 1000;
	while (retry) {
		if (auto res = cli.Post(endpoint, payload, "application/json")) {
			if (res->status != 200 && res->status != 204) {
				LogError("Code [{}] Error [{}]", res->status, res->body);
			}
			if (res->status == 429) {
				if (!res->body.empty()) {
					std::stringstream ss(res->body);
					Json::Value       response;

					try {
						ss >> response;
					}
					catch (std::exception const &ex) {
						LogDiscord("JSON serialization failure [{}] via [{}]", ex.what(), res->body);
					}

					retry_timer = std::stoi(response["retry_after"].asString()) + 500;
				}

				LogDiscord("Rate limited... retrying message in [{}ms]", retry_timer);
				std::this_thread::sleep_for(std::chrono::milliseconds(retry_timer + 500));
			}
			if (res->status == 204) {
				retry = false;
			}
			if (retries > MAX_RETRIES) {
				LogDiscord("Retries exceeded for player event message");
				retry = false;
			}

			retries++;
		}
	}
}

std::string Discord::FormatDiscordMessage(uint16 category_id, const std::string& message)
{
	if (category_id == Logs::LogCategory::MySQLQuery) {
		return fmt::format("```sql\n{}\n```", message);
	}

	return message + "\n";
}

bool Discord::ValidateWebhookUrl(const std::string& webhook_url)
{
	// validate
	if (webhook_url.empty()) {
		LogDiscord("[webhook_url] is empty");
		return false;
	}

	// validate
	if (!Strings::Contains(webhook_url, "http://") && !Strings::Contains(webhook_url, "https://")) {
		LogDiscord("[webhook_url] [{}] does not contain a valid http/s prefix.", webhook_url);
		return false;
	}

	return true;
}
