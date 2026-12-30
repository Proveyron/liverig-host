#pragma once
#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>
#include <atomic>
#include <memory>

class MainComponent;

// Local, loopback-only JSON control socket used by tools/liverig_mcp.py. It is deliberately not
// part of the audio path: every request is executed on the message thread, and only when the app
// was started with --control. One request per TCP connection keeps the implementation small and
// means an idle client can never hold the server thread.
class AutomationServer : private juce::Thread
{
public:
    explicit AutomationServer (MainComponent& c) : Thread ("LiveRig automation"), owner (c) {}
    ~AutomationServer() override { stop(); }

    bool start (int port);
    void stop();
    bool isRunning() const { return running.load(); }
    int getPort() const { return portNumber; }

private:
    void run() override;
    void serve (juce::StreamingSocket& conn);
    void writeResponse (juce::StreamingSocket& conn, const juce::var& response);
    juce::var handle (const juce::var& request);

    MainComponent& owner;
    juce::StreamingSocket listener;
    std::atomic<bool> running { false };
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
    int portNumber = 0;
};
