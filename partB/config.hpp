// config.hpp — load and validate config.json with errors that name the field.
//
// Part A requires the "server" section. Part B additionally requires
// "load_balancer" (parsed by the Part B binary; ignored here). Every required
// field is checked for presence and type; a violation throws ConfigError whose
// message names the offending field, e.g. "missing required field 'server.port'".
#ifndef ACN_CONFIG_HPP
#define ACN_CONFIG_HPP

#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "json.hpp"

struct ConfigError : std::runtime_error {
    explicit ConfigError(const std::string& m) : std::runtime_error(m) {}
};

struct ServerConfig {
    std::string ip;
    int port = 0;
    int server_threads = 0;
    int client_threads = 0;
};

struct BackendConfig {
    std::string ip;
    int port = 0;
};

struct LoadBalancerConfig {
    std::string ip;
    int port = 0;
    int health_interval_ms = 0;
    std::vector<BackendConfig> backends;
};

class Config {
public:
    ServerConfig server;
    LoadBalancerConfig load_balancer;
    bool has_load_balancer = false;

    // Load and validate. require_lb controls whether the load_balancer section
    // is mandatory (Part B) or optional (Part A).
    static Config load(const std::string& path, bool require_lb = false) {
        std::ifstream in(path, std::ios::binary);
        if (!in)
            throw ConfigError("error: cannot open config file '" + path + "'");
        std::stringstream ss;
        ss << in.rdbuf();
        std::string text = ss.str();

        acnjson::ValuePtr root;
        try {
            acnjson::Parser p(text);
            root = p.parse();
        } catch (const std::exception& e) {
            throw ConfigError(std::string("error: ") + e.what());
        }
        if (!root->is_object())
            throw ConfigError("error: config root must be a JSON object");

        Config cfg;
        auto server = expect_object(root, "server");
        cfg.server.ip = expect_string(server, "server", "ip");
        cfg.server.port = expect_int(server, "server", "port");
        cfg.server.server_threads = expect_int(server, "server", "server_threads");
        cfg.server.client_threads = expect_int(server, "server", "client_threads");

        auto lbit = root->object.find("load_balancer");
        if (lbit == root->object.end()) {
            if (require_lb)
                throw ConfigError("error: missing required field 'load_balancer'");
        } else {
            cfg.has_load_balancer = true;
            auto lb = lbit->second;
            if (!lb->is_object())
                throw ConfigError("error: field 'load_balancer' must be an object");
            cfg.load_balancer.ip = expect_string(lb, "load_balancer", "ip");
            cfg.load_balancer.port = expect_int(lb, "load_balancer", "port");
            cfg.load_balancer.health_interval_ms =
                expect_int(lb, "load_balancer", "health_interval_ms");
            auto bit = lb->object.find("backends");
            if (bit == lb->object.end())
                throw ConfigError("error: missing required field 'load_balancer.backends'");
            if (!bit->second->is_array())
                throw ConfigError("error: field 'load_balancer.backends' must be an array");
            for (size_t k = 0; k < bit->second->array.size(); k++) {
                auto e = bit->second->array[k];
                std::string ctx = "load_balancer.backends[" + std::to_string(k) + "]";
                if (!e->is_object())
                    throw ConfigError("error: field '" + ctx + "' must be an object");
                BackendConfig bc;
                bc.ip = expect_string(e, ctx, "ip");
                bc.port = expect_int(e, ctx, "port");
                cfg.load_balancer.backends.push_back(bc);
            }
            if (cfg.load_balancer.backends.size() != 4)
                throw ConfigError("error: field 'load_balancer.backends' must hold exactly four entries");
        }
        return cfg;
    }

private:
    static acnjson::ValuePtr expect_object(const acnjson::ValuePtr& obj,
                                           const std::string& key) {
        auto it = obj->object.find(key);
        if (it == obj->object.end())
            throw ConfigError("error: missing required field '" + key + "'");
        if (!it->second->is_object())
            throw ConfigError("error: field '" + key + "' must be an object");
        return it->second;
    }

    static std::string expect_string(const acnjson::ValuePtr& obj,
                                     const std::string& ctx,
                                     const std::string& key) {
        auto it = obj->object.find(key);
        if (it == obj->object.end())
            throw ConfigError("error: missing required field '" + ctx + "." + key + "'");
        if (!it->second->is_string())
            throw ConfigError("error: field '" + ctx + "." + key + "' must be a string");
        return it->second->str;
    }

    static int expect_int(const acnjson::ValuePtr& obj,
                          const std::string& ctx,
                          const std::string& key) {
        auto it = obj->object.find(key);
        if (it == obj->object.end())
            throw ConfigError("error: missing required field '" + ctx + "." + key + "'");
        if (!it->second->is_number())
            throw ConfigError("error: field '" + ctx + "." + key + "' must be a number");
        double d = it->second->number;
        return static_cast<int>(d);
    }
};

#endif // ACN_CONFIG_HPP
