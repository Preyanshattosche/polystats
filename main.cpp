#define CPPHTTPLIB_OPENSSL_SUPPORT
#include "httplib.h"
#include "json.hpp"
#include <iostream>
#include <algorithm>
#include <string>
#include <chrono>
#include <mutex>

using namespace std;
using json = nlohmann::json;

string toLower(string data) {
    transform(data.begin(), data.end(), data.begin(),
        [](unsigned char c) { return tolower(c); });
    return data;
}

httplib::Headers makePolymarketHeaders() {
    return {
        {"User-Agent", "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0.0.0 Safari/537.36"},
        {"Accept", "application/json, */*"},
        {"Accept-Encoding", "identity"}
    };
}

int main() {
    httplib::Server svr;

    mutex state_mutex;
    json cached_data = json::array();
    auto last_fetch = chrono::steady_clock::now() - chrono::seconds(60);

    cout << "==========================================" << endl;
    cout << "   POLYMARKET BACKEND RUNNING (Port 3000) " << endl;
    cout << "==========================================" << endl;

    svr.Get("/api", [&](const httplib::Request& req, httplib::Response& res) {
        res.set_header("Access-Control-Allow-Origin", "*");

        try {
            string search_query = "";
            if (req.has_param("q")) {
                search_query = toLower(req.get_param_value("q"));
            }

            lock_guard<mutex> lock(state_mutex);
            auto now = chrono::steady_clock::now();
            auto elapsed = chrono::duration_cast<chrono::seconds>(now - last_fetch).count();

            if (cached_data.empty() || elapsed >= 5) {
                httplib::Client cli("https://gamma-api.polymarket.com");
                cli.enable_server_certificate_verification(false);
                cli.set_connection_timeout(15, 0);
                cli.set_read_timeout(15, 0);
                cli.set_keep_alive(false);

                auto result = cli.Get("/events?limit=50&active=true&closed=false", makePolymarketHeaders());

                if (result && result->status == 200) {
                    cached_data = json::parse(result->body);
                    last_fetch = now;
                    cout << "[SUCCESS] Found " << cached_data.size() << " matches." << endl;
                } else {
                    cout << "[API WARN] Status: "
                         << (result ? to_string(result->status) : "No response / SSL failed")
                         << (cached_data.empty() ? " (no cache yet)" : " (serving cached data)")
                         << endl;
                    if (result && !result->body.empty()) {
                        cout << "[API BODY] " << result->body.substr(0, min<size_t>(200, result->body.size())) << endl;
                    }
                }
            }

            if (cached_data.empty()) {
                res.status = 502;
                res.set_content("Error fetching data from Polymarket", "text/plain");
                return;
            }

            json filtered_data = json::array();
            for (auto& event : cached_data) {
                if (event.contains("title") && event["title"].is_string()) {
                    string title_lower = toLower(event["title"].get<string>());
                    if (search_query.empty() || title_lower.find(search_query) != string::npos) {
                        filtered_data.push_back(event);
                    }
                }
            }

            res.set_content(filtered_data.dump(), "application/json");
        } catch (const exception& e) {
            cout << "[ERROR] " << e.what() << endl;
            res.status = 500;
            res.set_content("Server Error", "text/plain");
        }
    });

    svr.Get("/api/history", [&](const httplib::Request& req, httplib::Response& res) {
        res.set_header("Access-Control-Allow-Origin", "*");

        if (!req.has_param("token") || req.get_param_value("token").empty()) {
            res.status = 400;
            res.set_content(R"({"error":"Missing token parameter"})", "application/json");
            return;
        }

        string token = req.get_param_value("token");
        string interval = req.has_param("interval") ? req.get_param_value("interval") : "1d";
        string fidelity = req.has_param("fidelity") ? req.get_param_value("fidelity") : "60";
        string path = "/prices-history?market=" + token + "&interval=" + interval + "&fidelity=" + fidelity;

        httplib::Client clob_cli("https://clob.polymarket.com");
        clob_cli.enable_server_certificate_verification(false);
        clob_cli.set_connection_timeout(15, 0);
        clob_cli.set_read_timeout(15, 0);
        clob_cli.set_keep_alive(false);

        auto result = clob_cli.Get(path.c_str(), makePolymarketHeaders());
        if (result && result->status == 200) {
            res.set_content(result->body, "application/json");
        } else {
            cout << "[HISTORY WARN] Token " << token << " status: "
                 << (result ? to_string(result->status) : "No response / SSL failed") << endl;
            res.status = 502;
            res.set_content(R"({"history":[],"error":"Failed to fetch price history"})", "application/json");
        }
    });

    svr.listen("0.0.0.0", 3000);
    return 0;
}