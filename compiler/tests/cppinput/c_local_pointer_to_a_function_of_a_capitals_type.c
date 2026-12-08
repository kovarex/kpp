/* Local pointers to functions whose type is in capitals, as OpenSSL's statem.c `WORK_STATE (*post_work)(SSL_CONNECTION
   *s, WORK_STATE wst);` and `MSG_PROCESS_RETURN (*process_message)(SSL_CONNECTION *s, PACKET *pkt);`: no macro's
   statement, which the parse took them for ("expected ')'"). */
typedef enum
{
    WORK_ERROR,
    WORK_MORE,
    WORK_FINISHED
} WORK_STATE;

typedef enum
{
    MSG_PROCESS_ERROR,
    MSG_PROCESS_FINISHED_READING
} MSG_PROCESS_RETURN;

typedef struct
{
    int length;
} PACKET;

static WORK_STATE finish(int *s, WORK_STATE wst)
{
    *s += 1;
    return wst == WORK_MORE ? WORK_FINISHED : WORK_ERROR;
}

static MSG_PROCESS_RETURN read_message(int *s, PACKET *pkt)
{
    *s += pkt->length;
    return MSG_PROCESS_FINISHED_READING;
}

int main(void)
{
    WORK_STATE (*post_work)(int *s, WORK_STATE wst);
    MSG_PROCESS_RETURN (*process_message)(int *s, PACKET *pkt);
    PACKET packet = { 3 };
    int steps = 0;
    post_work = finish;
    process_message = read_message;
    if (post_work(&steps, WORK_MORE) != WORK_FINISHED || process_message(&steps, &packet) != MSG_PROCESS_FINISHED_READING)
        return 1;
    return steps == 4 ? 0 : 2;
}
