/* Conversation with the LLM */
#ifndef AGENT_H
#define AGENT_H

/* Handles one message of the user, including all tool calls, and prints the answer */
void agent_chat(const char *text);

/* Forgets the conversation; loaded functions are not affected */
void agent_reset(void);

/* Prints the models the server offers. */
void agent_list_models(void);

enum agent_debug {
    AGENT_DEBUG_OFF = 0,
    AGENT_DEBUG_ON, /* new messages, reasoning, answers, tokens and time */
    AGENT_DEBUG_RAW, /* the complete JSON in both directions */
};

/* Prints what is sent to and received from the LLM. Off after a reboot. */
void agent_set_debug(enum agent_debug mode);

#endif
