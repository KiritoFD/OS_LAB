// Shell.

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <errno.h>
#include <unistd.h>

// Parsed command representation
#define EXEC 1
#define REDIR 2
#define PIPE 3
#define LIST 4
#define BACK 5

#define MAXARGS 10

struct cmd {
    int type;
};

struct execcmd {
    int type;
    char *argv[MAXARGS];
    char *eargv[MAXARGS];
};

struct redircmd {
    int type;
    struct cmd *cmd;
    char *file;
    char *efile;
    int mode;
    int fd;
};

struct pipecmd {
    int type;
    struct cmd *left;
    struct cmd *right;
};

struct listcmd {
    int type;
    struct cmd *left;
    struct cmd *right;
};

struct backcmd {
    int type;
    struct cmd *cmd;
};

int fork1(void);

struct cmd *parsecmd(char *);
static int parse_error;
static int last_status;
static void expand_status(char *buf, size_t size);
static void reap_background(void);
static int run_command(struct cmd *cmd);

#define MAXN 10000
static char parse_mem[MAXN];
static size_t parse_used;

void *malloc1(size_t sz)
{
    if (sz > MAXN - parse_used) {
        fprintf(stderr, "malloc1: memory used out\n");
        exit(1);
    }
    void *result = &parse_mem[parse_used];
    parse_used += sz;
    return result;
}

void malloc_reset(void)
{
    parse_used = 0;
}

void PANIC(char *s)
{
    fprintf(stderr, "%s\n", s);
    exit(1);
}

// Execute cmd.  Never returns.
void runcmd(struct cmd *cmd)
{
    int p[2];
    struct backcmd *bcmd;
    struct execcmd *ecmd;
    struct listcmd *lcmd;
    struct pipecmd *pcmd;
    struct redircmd *rcmd;

    if (cmd == 0)
        exit(0);

    switch (cmd->type) {
    default:
        PANIC("runcmd");

    case EXEC:
        ecmd = (struct execcmd *)cmd;
        if (ecmd->argv[0] == 0)
            exit(0);
        if (strcmp(ecmd->argv[0], "cd") == 0) {
            if (ecmd->argv[1] == NULL || ecmd->argv[2] != NULL ||
                chdir(ecmd->argv[1]) < 0)
                exit(1);
            exit(0);
        }
        execv(ecmd->argv[0], ecmd->argv);
        if (errno == ENOENT && strchr(ecmd->argv[0], '/') == NULL) {
            char root_program[64];
            snprintf(root_program, sizeof(root_program), "/%s", ecmd->argv[0]);
            execv(root_program, ecmd->argv);
            execv("/tools", ecmd->argv);
        }
        fprintf(stderr, "exec %s failed\n", ecmd->argv[0]);
        exit(errno == ENOENT ? 127 : 126);

    case REDIR: {
        rcmd = (struct redircmd *)cmd;
        int fd = open(rcmd->file, rcmd->mode, 0666);
        if (fd < 0) {
            fprintf(stderr, "open %s failed\n", rcmd->file);
            exit(1);
        }
        if (dup2(fd, rcmd->fd) < 0) {
            fprintf(stderr, "dup2 failed\n");
            exit(1);
        }
        if (fd != rcmd->fd)
            close(fd);
        runcmd(rcmd->cmd);
        break;
    }

    case LIST:
        lcmd = (struct listcmd *)cmd;
        if (lcmd->left != NULL && lcmd->left->type == EXEC &&
            ((struct execcmd *)lcmd->left)->argv[0] != NULL &&
            strcmp(((struct execcmd *)lcmd->left)->argv[0], "cd") == 0) {
            struct execcmd *cd = (struct execcmd *)lcmd->left;
            if (cd->argv[1] == NULL || cd->argv[2] != NULL ||
                chdir(cd->argv[1]) < 0)
                exit(1);
        } else {
            int pid = fork1();
            if (pid < 0) {
                fprintf(stderr, "fork failed\n");
                exit(1);
            }
            if (pid == 0)
                runcmd(lcmd->left);
            waitpid(pid, NULL, 0);
        }
        runcmd(lcmd->right);
        break;

    case PIPE:
        pcmd = (struct pipecmd *)cmd;
        if (pipe(p) < 0) {
            fprintf(stderr, "pipe failed\n");
            exit(1);
        }
        int left_pid = fork1();
        if (left_pid < 0) {
            close(p[0]);
            close(p[1]);
            fprintf(stderr, "fork failed\n");
            exit(1);
        }
        if (left_pid == 0) {
            if (dup2(p[1], 1) < 0)
                PANIC("dup2");
            close(p[0]);
            close(p[1]);
            runcmd(pcmd->left);
        }
        int right_pid = fork1();
        if (right_pid < 0) {
            close(p[0]);
            close(p[1]);
            waitpid(left_pid, NULL, 0);
            fprintf(stderr, "fork failed\n");
            exit(1);
        }
        if (right_pid == 0) {
            if (dup2(p[0], 0) < 0)
                PANIC("dup2");
            close(p[0]);
            close(p[1]);
            runcmd(pcmd->right);
        }
        close(p[0]);
        close(p[1]);
        waitpid(left_pid, NULL, 0);
        waitpid(right_pid, NULL, 0);
        break;

    case BACK:
        bcmd = (struct backcmd *)cmd;
        int background_pid = fork1();
        if (background_pid < 0) {
            fprintf(stderr, "fork failed\n");
            exit(1);
        }
        if (background_pid == 0)
            runcmd(bcmd->cmd);
        break;
    }
    exit(0);
}

int getcmd(char *buf, int nbuf)
{
    fprintf(stderr, "$ ");
    malloc_reset();
    memset(buf, 0, nbuf);
    fgets(buf, nbuf, stdin);
    if (buf[0] == 0) // EOF
        return -1;
    return 0;
}

int main(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    static char buf[1024];
    int fd;

    // Ensure that three file descriptors are open.
    while ((fd = open("console", O_RDWR)) >= 0) {
        if (fd >= 3) {
            close(fd);
            break;
        }
    }

    // Read and run input commands.
    while (getcmd(buf, sizeof(buf)) >= 0) {
        expand_status(buf, sizeof(buf));
        struct cmd *cmd = parsecmd(buf);
        reap_background();
        if (cmd == NULL) {
            last_status = 2;
            continue;
        }
        last_status = run_command(cmd);
    }
}

static void reap_background(void)
{
    int status;
    while (waitpid(-1, &status, WNOHANG) > 0)
        ;
}

static void expand_status(char *buf, size_t size)
{
    char replacement[16];
    char expanded[1024];
    char quote = 0;
    snprintf(replacement, sizeof(replacement), "%d", last_status);
    size_t out = 0;
    for (size_t i = 0; buf[i] != 0; i++) {
        const char *text = buf + i;
        size_t length = 1;
        if (quote != '\'' && buf[i] == '\\') {
            if (out + 2 >= sizeof(expanded))
                break;
            expanded[out++] = buf[i++];
            if (buf[i] != 0)
                expanded[out++] = buf[i];
            continue;
        }
        if ((quote == 0 && (buf[i] == '\'' || buf[i] == '"')) ||
            (quote != 0 && buf[i] == quote)) {
            quote = quote == 0 ? buf[i] : 0;
        }
        if (quote != '\'' && buf[i] == '$' && buf[i + 1] == '?') {
            text = replacement;
            length = strlen(replacement);
            i++;
        }
        if (out + length >= sizeof(expanded))
            break;
        memcpy(expanded + out, text, length);
        out += length;
    }
    expanded[out] = 0;
    if (out >= size)
        out = size - 1;
    memcpy(buf, expanded, out);
    buf[out] = 0;
}

int fork1(void)
{
    int pid;

    pid = fork();
    return pid;
}

static int child_status(int pid)
{
    int status = 0;
    if (waitpid(pid, &status, 0) != pid)
        return 1;
    return WIFEXITED(status) ? WEXITSTATUS(status) :
           WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 1;
}

static int run_command(struct cmd *cmd)
{
    if (cmd == NULL)
        return 0;
    if (cmd->type == LIST) {
        struct listcmd *list = (struct listcmd *)cmd;
        run_command(list->left);
        reap_background();
        return run_command(list->right);
    }
    if (cmd->type == EXEC) {
        struct execcmd *exec = (struct execcmd *)cmd;
        if (exec->argv[0] != NULL && strcmp(exec->argv[0], "cd") == 0) {
            if (exec->argv[1] == NULL || exec->argv[2] != NULL ||
                chdir(exec->argv[1]) < 0) {
                fprintf(stderr, "cannot cd %s\n",
                        exec->argv[1] == NULL ? "" : exec->argv[1]);
                return 1;
            }
            return 0;
        }
    }
    if (cmd->type == BACK) {
        struct backcmd *back = (struct backcmd *)cmd;
        int pid = fork1();
        if (pid < 0) {
            fprintf(stderr, "fork failed\n");
            return 1;
        }
        if (pid == 0)
            runcmd(back->cmd);
        return 0;
    }
    int pid = fork1();
    if (pid < 0) {
        fprintf(stderr, "fork failed\n");
        return 1;
    }
    if (pid == 0)
        runcmd(cmd);
    return child_status(pid);
}

// Constructors

struct cmd *execcmd(void)
{
    struct execcmd *cmd;

    cmd = malloc1(sizeof(*cmd));
    memset(cmd, 0, sizeof(*cmd));
    cmd->type = EXEC;
    return (struct cmd *)cmd;
}

struct cmd *redircmd(struct cmd *subcmd, char *file, char *efile, int mode,
                     int fd)
{
    struct redircmd *cmd;

    cmd = malloc1(sizeof(*cmd));
    memset(cmd, 0, sizeof(*cmd));
    cmd->type = REDIR;
    cmd->cmd = subcmd;
    cmd->file = file;
    cmd->efile = efile;
    cmd->mode = mode;
    cmd->fd = fd;
    return (struct cmd *)cmd;
}

struct cmd *pipecmd(struct cmd *left, struct cmd *right)
{
    struct pipecmd *cmd;

    cmd = malloc1(sizeof(*cmd));
    memset(cmd, 0, sizeof(*cmd));
    cmd->type = PIPE;
    cmd->left = left;
    cmd->right = right;
    return (struct cmd *)cmd;
}

struct cmd *listcmd(struct cmd *left, struct cmd *right)
{
    struct listcmd *cmd;

    cmd = malloc1(sizeof(*cmd));
    memset(cmd, 0, sizeof(*cmd));
    cmd->type = LIST;
    cmd->left = left;
    cmd->right = right;
    return (struct cmd *)cmd;
}

struct cmd *backcmd(struct cmd *subcmd)
{
    struct backcmd *cmd;

    cmd = malloc1(sizeof(*cmd));
    memset(cmd, 0, sizeof(*cmd));
    cmd->type = BACK;
    cmd->cmd = subcmd;
    return (struct cmd *)cmd;
}

// Parsing

char whitespace[] = " \t\r\n\v";
char symbols[] = "<|>&;()";

int gettoken(char **ps, char *es, char **q, char **eq)
{
    char *s = *ps;
    while (s < es && strchr(whitespace, *s))
        s++;
    if (q)
        *q = s;
    int ret = *s;
    switch (*s) {
    case 0:
        break;
    case '|':
    case '(':
    case ')':
    case ';':
    case '&':
    case '<':
        s++;
        break;
    case '>':
        s++;
        if (*s == '>') {
            ret = '+';
            s++;
        }
        break;
    default:
        ret = 'a';
        {
            char *read = s;
            char *write = s;
            char quote = 0;
            while (read < es) {
                char c = *read;
                if (quote == 0 &&
                    (strchr(whitespace, c) || strchr(symbols, c)))
                    break;
                if (quote != '\'' && c == '\\') {
                    read++;
                    if (read == es) {
                        parse_error = 1;
                        break;
                    }
                    *write++ = *read++;
                } else if (quote == 0 && (c == '\'' || c == '"')) {
                    quote = c;
                    read++;
                } else if (quote != 0 && c == quote) {
                    quote = 0;
                    read++;
                } else {
                    *write++ = c;
                    read++;
                }
            }
            if (quote != 0)
                parse_error = 1;
            s = read;
            if (eq)
                *eq = write;
        }
        break;
    }
    if (eq && ret != 'a')
        *eq = s;

    while (s < es && strchr(whitespace, *s))
        s++;
    *ps = s;
    return ret;
}

int peek(char **ps, char *es, char *toks)
{
    char *s;

    s = *ps;
    while (s < es && strchr(whitespace, *s))
        s++;
    *ps = s;
    return *s && strchr(toks, *s);
}

struct cmd *parseline(char **, char *);
struct cmd *parsepipe(char **, char *);
struct cmd *parseexec(char **, char *);
struct cmd *nulterminate(struct cmd *);

struct cmd *parsecmd(char *s)
{
    char *es;
    struct cmd *cmd;

    parse_error = 0;
    es = s + strlen(s);
    cmd = parseline(&s, es);
    peek(&s, es, "");
    if (s != es) {
        fprintf(stderr, "leftovers: %s\n", s);
        parse_error = 1;
    }
    if (parse_error) {
        fprintf(stderr, "syntax error\n");
        return 0;
    }
    nulterminate(cmd);
    return cmd;
}

struct cmd *parseline(char **ps, char *es)
{
    struct cmd *cmd;

    cmd = parsepipe(ps, es);
    while (peek(ps, es, "&")) {
        gettoken(ps, es, 0, 0);
        cmd = backcmd(cmd);
    }
    if (peek(ps, es, ";")) {
        gettoken(ps, es, 0, 0);
        cmd = listcmd(cmd, parseline(ps, es));
    }
    return cmd;
}

struct cmd *parsepipe(char **ps, char *es)
{
    struct cmd *cmd;

    cmd = parseexec(ps, es);
    if (peek(ps, es, "|")) {
        gettoken(ps, es, 0, 0);
        if (*ps >= es || peek(ps, es, ")&;|")) {
            parse_error = 1;
            return cmd;
        }
        cmd = pipecmd(cmd, parsepipe(ps, es));
    }
    return cmd;
}

struct cmd *parseredirs(struct cmd *cmd, char **ps, char *es)
{
    int tok;
    char *q, *eq;

    while (peek(ps, es, "<>")) {
        tok = gettoken(ps, es, 0, 0);
        if (gettoken(ps, es, &q, &eq) != 'a') {
            parse_error = 1;
            return cmd;
        }
        switch (tok) {
        case '<':
            cmd = redircmd(cmd, q, eq, O_RDONLY, 0);
            break;
        case '>':
            cmd = redircmd(cmd, q, eq, O_WRONLY | O_CREAT | O_TRUNC, 1);
            break;
        case '+': // >>
            cmd = redircmd(cmd, q, eq, O_WRONLY | O_CREAT | O_APPEND, 1);
            break;
        }
    }
    return cmd;
}

struct cmd *parseblock(char **ps, char *es)
{
    struct cmd *cmd;

    if (!peek(ps, es, "("))
        PANIC("parseblock");
    gettoken(ps, es, 0, 0);
    cmd = parseline(ps, es);
    if (!peek(ps, es, ")")) {
        parse_error = 1;
        return cmd;
    }
    gettoken(ps, es, 0, 0);
    cmd = parseredirs(cmd, ps, es);
    return cmd;
}

struct cmd *parseexec(char **ps, char *es)
{
    char *q, *eq;
    int tok, argc;
    struct execcmd *cmd;
    struct cmd *ret;

    if (peek(ps, es, "("))
        return parseblock(ps, es);

    ret = execcmd();
    cmd = (struct execcmd *)ret;

    argc = 0;
    ret = parseredirs(ret, ps, es);
    while (!peek(ps, es, "|)&;")) {
        if ((tok = gettoken(ps, es, &q, &eq)) == 0)
            break;
        if (tok != 'a') {
            parse_error = 1;
            break;
        }
        cmd->argv[argc] = q;
        cmd->eargv[argc] = eq;
        argc++;
        if (argc >= MAXARGS) {
            parse_error = 1;
            return ret;
        }
        ret = parseredirs(ret, ps, es);
    }
    cmd->argv[argc] = 0;
    cmd->eargv[argc] = 0;
    return ret;
}

// NUL-terminate all the counted strings.
struct cmd *nulterminate(struct cmd *cmd)
{
    int i;
    struct backcmd *bcmd;
    struct execcmd *ecmd;
    struct listcmd *lcmd;
    struct pipecmd *pcmd;
    struct redircmd *rcmd;

    if (cmd == 0)
        return 0;

    switch (cmd->type) {
    case EXEC:
        ecmd = (struct execcmd *)cmd;
        for (i = 0; ecmd->argv[i]; i++)
            *ecmd->eargv[i] = 0;
        break;

    case REDIR:
        rcmd = (struct redircmd *)cmd;
        nulterminate(rcmd->cmd);
        *rcmd->efile = 0;
        break;

    case PIPE:
        pcmd = (struct pipecmd *)cmd;
        nulterminate(pcmd->left);
        nulterminate(pcmd->right);
        break;

    case LIST:
        lcmd = (struct listcmd *)cmd;
        nulterminate(lcmd->left);
        nulterminate(lcmd->right);
        break;

    case BACK:
        bcmd = (struct backcmd *)cmd;
        nulterminate(bcmd->cmd);
        break;
    }
    return cmd;
}
