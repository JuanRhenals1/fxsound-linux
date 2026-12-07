/*
FxSound - Linux port
Copyright (C) 2026 FxSound contributors

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU Affero General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

Single instance on Linux. On Windows JUCE forwards the command line of a
second FxSound to the running one (anotherInstanceStarted); on Linux that
part of JUCE is not implemented (MessageManager::broadcastMessage is a TODO).
This does the same with an InterProcessLock and a named pipe.
*/
#pragma once

#include <JuceHeader.h>
#include <functional>
#include <unistd.h>

namespace FxLinux {

class InstanceChannel final : public InterprocessConnection
{
public:
    using Handler = std::function<void(const String&)>;

    explicit InstanceChannel(Handler handler)
        : InterprocessConnection(true, 0x46785364), handler_(std::move(handler))
    {
    }

    ~InstanceChannel() override { disconnect(); }

    /* Primary instance: wait for command lines from later instances. */
    bool listen() { return createPipe(pipeName(), -1, false); }

    /* Later instance: hand the command line to the running one. */
    static bool send(const String& command_line)
    {
        InstanceChannel channel(nullptr);
        if (!channel.connectToPipe(pipeName(), 2000))
            return false;
        MemoryBlock message(command_line.toRawUTF8(), command_line.getNumBytesAsUTF8() + 1);
        return channel.sendMessage(message);
    }

    static String pipeName() { return "FxSound-" + String((int)getuid()); }

private:
    void connectionMade() override {}

    void connectionLost() override
    {
        // The pipe serves one client at a time: open it again for the next one.
        if (handler_ != nullptr)
        {
            MessageManager::callAsync([safe = WeakReference<InstanceChannel>(this)]()
            {
                if (safe != nullptr)
                {
                    safe->disconnect();
                    safe->listen();
                }
            });
        }
    }

    void messageReceived(const MemoryBlock& message) override
    {
        if (handler_ != nullptr)
            handler_(message.toString());
    }

    Handler handler_;

    JUCE_DECLARE_WEAK_REFERENCEABLE(InstanceChannel)
};

} // namespace FxLinux
