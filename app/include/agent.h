/* Conversation with the LLM */
#ifndef AGENT_H
#define AGENT_H

/* Handles one message of the user, including all tool calls, and prints the answer */
void agent_chat(const char *text);

/* Forgets the conversation; loaded functions are not affected */
void agent_reset(void);

/* Prints the models the server offers. If there is only one, selects it. */
void agent_list_models(void);

#endif
