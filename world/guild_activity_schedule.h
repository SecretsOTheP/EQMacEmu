#pragma once

#include <chrono>
#include <optional>

// U.S. Central civil time uses UTC-6 in standard time and UTC-5 in daylight
// time. The current U.S. rule starts DST on March's second Sunday at 2 AM
// standard time (08:00 UTC) and ends it on November's first Sunday at 2 AM
// daylight time (07:00 UTC). The process timezone is deliberately irrelevant.
class GuildActivitySchedule {
public:
	using Clock = std::chrono::system_clock;

	struct CentralTime {
		std::chrono::sys_days day;
		std::chrono::minutes since_midnight;
	};

	static CentralTime ToCentral(Clock::time_point now)
	{
		using namespace std::chrono;
		const auto year = year_month_day{floor<days>(now)}.year();
		const auto daylight_starts = sys_days{year / March / Sunday[2]} + hours{8};
		const auto daylight_ends = sys_days{year / November / Sunday[1]} + hours{7};
		const bool daylight = now >= daylight_starts && now < daylight_ends;
		const auto local = now - (daylight ? hours{5} : hours{6});
		const auto day = floor<days>(local);
		return {day, duration_cast<minutes>(local - day)};
	}

	static std::chrono::sys_days ReportWeekStart(Clock::time_point now)
	{
		using namespace std::chrono;
		const auto central_day = ToCentral(now).day;
		return central_day - days{weekday{central_day}.iso_encoding() - 1};
	}

	bool ShouldAttempt(Clock::time_point now)
	{
		using namespace std::chrono;
		const auto central = ToCentral(now);
		if (central.since_midnight < hours{6} ||
			(last_successful_day && central.day <= *last_successful_day) ||
			(next_attempt && now < *next_attempt)) {
			return false;
		}
		// A failed attempt is eligible for a retry in one hour.
		next_attempt = now + hours{1};
		return true;
	}

	void MarkSuccessful(Clock::time_point attempted_at)
	{
		last_successful_day = ToCentral(attempted_at).day;
		next_attempt.reset();
	}

private:
	std::optional<std::chrono::sys_days> last_successful_day;
	std::optional<Clock::time_point> next_attempt;
};
