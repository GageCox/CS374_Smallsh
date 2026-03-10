#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <signal.h>

#define MAX_CHARS 2048
#define MAX_ARGS 512

typedef struct {
    char* args[MAX_ARGS];
    char* input_file;
    char* output_file;
    int background;
} Command;

// Global Variables
int last_status = 0;
int foreground_only = 0;
int background_count = 0;
pid_t background_pids[100];

// handle SIGTSTP
void sigtstp_handler(int sig)
{
    if (foreground_only == 0)
    {
        foreground_only = 1;
        char* message = "\nEntering foreground-only mode (& is now ignored)\n";
        write(STDOUT_FILENO, message, strlen(message));
    }

    else
    {
        foreground_only = 0;
        char* message = "\nExiting foreground-only mode\n";
        write(STDOUT_FILENO, message, strlen(message));
    }
}

// print status of background processes
void print_background_status()
{
    int status;
    pid_t pid;

    while ((pid = waitpid(-1, &status, WNOHANG)) > 0)
    {
        if (WIFEXITED(status))
        {
            printf("background pid %d is done: exit value %d\n", pid, WEXITSTATUS(status));
        }
        else if (WIFSIGNALED(status))
        {
            printf("background pid %d is done: terminated by signal %d\n", pid, WTERMSIG(status));
        }
        fflush(stdout);
    }
}

// Parse input and fill command struct
void parse_command(char* line, Command* cmd)
{
    cmd->input_file = NULL;
    cmd->output_file = NULL;
    cmd->background = 0;

    int i = 0;
    char* token = strtok(line, " ");

    while (token != NULL)
    {
        if (strcmp(token, "<") == 0)
            cmd->input_file = strtok(NULL, " ");
        else if (strcmp(token, ">") == 0)
            cmd->output_file = strtok(NULL, " ");
        else
            cmd->args[i++] = token;
        token = strtok(NULL, " ");
    }
    
    cmd->args[i] = NULL;

    if (i > 0 && strcmp(cmd->args[i-1], "&") == 0)
    {
        cmd->background = 1;
        cmd->args[i -1] = NULL;
    }
}

// handle built-in commands
int builtin_commands(Command* cmd)
{
    if (strcmp(cmd->args[0], "exit") == 0)
    {
        for (int i = 0; i < background_count; i++)
            kill(background_pids[i], SIGTERM);
        exit(0);
    }
    
    if (strcmp(cmd->args[0], "cd") == 0)
    {
        if (cmd->args[1] == NULL)
            chdir(getenv("HOME"));
        else
            chdir(cmd->args[1]);
        return 1;
    }

    if (strcmp(cmd->args[0], "status") == 0)
    {
        if (WIFEXITED(last_status))
            printf("exit value %d\n", WEXITSTATUS(last_status));
        else
            printf("terminated by signal %d\n", WTERMSIG(last_status));
        fflush(stdout);
        return 1;
    }

    return 0;
}

// output redirection
void redirection_handler(Command* cmd, int is_background)
{
    // Input
    if (cmd->input_file != NULL)
    {
        int file = open(cmd->input_file, O_RDONLY);
        if (file == -1)
        {
            printf("cannot open %s for input\n", cmd->input_file);
            fflush(stdout);
            exit(1);
        }
        dup2(file, 0);
        close(file);
    }

    else if (is_background)
    {
        int devNull = open("/dev/null", O_RDONLY);
        dup2(devNull, 0);
        close(devNull);
    }

    // Output
    if (cmd->output_file != NULL)
    {
        int file = open(cmd->output_file, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (file == -1)
        {
            printf("cannot open %s for output\n", cmd->output_file);
            fflush(stdout);
            exit(1);
        }
        dup2(file, 1);
        close(file);
    }

    else if (is_background)
    {
        int devNull = open("/dev/null", O_WRONLY);
        dup2(devNull, 1);
        close(devNull);
    }
}

void other_commands(Command* cmd)
{
    int is_background = cmd->background && !foreground_only;

    pid_t spawn_pid = fork();

    switch (spawn_pid) 
    {
        case -1:
            perror("fork");
            exit(1);

        case 0:
        {
            struct sigaction sa_int = {0};
            if (!is_background)
                sa_int.sa_handler = SIG_DFL;
            else
                sa_int.sa_handler = SIG_IGN;
            sigemptyset(&sa_int.sa_mask);
            sigaction(SIGINT, &sa_int, NULL);

            struct sigaction sa_tstp = {0};
            sa_tstp.sa_handler = SIG_IGN;
            sigemptyset(&sa_tstp.sa_mask);
            sigaction(SIGTSTP, &sa_tstp, NULL);

            redirection_handler(cmd, is_background);

            execvp(cmd->args[0], cmd->args);

            // if execute fails
            printf("%s: no such file or directory\n", cmd->args[0]);
            fflush(stdout);
            exit(1);
        }

        default:
        {
            if (is_background)
            {
                printf("background pid is %d\n", spawn_pid);
                fflush(stdout);
                background_pids[background_count++] = spawn_pid;
            }

            else
            {
                waitpid(spawn_pid, &last_status, 0);

                if(WIFSIGNALED(last_status))
                {
                    printf("terminated by signal %d\n", WTERMSIG(last_status));
                    fflush(stdout);
                }
            }
        }
    }
}

int main()
{
    char* line = NULL;
    size_t len = 0;

    struct sigaction sa_int = {0};
    sa_int.sa_handler = SIG_IGN;
    sigemptyset(&sa_int.sa_mask);
    sigaction(SIGINT, &sa_int, NULL);

    struct sigaction sa_tstp = {0};
    sa_tstp.sa_handler = sigtstp_handler;
    sigemptyset(&sa_tstp.sa_mask);
    sa_tstp.sa_flags = SA_RESTART;
    sigaction(SIGTSTP, &sa_tstp, NULL);

    while (1) 
    {
        print_background_status();

        printf(": ");
        fflush(stdout);

        getline(&line, &len, stdin);

        line[strcspn(line, "\n")] = '\0';

        // Ignore comment/blank lines
        if (line[0] == '\0' || line[0] == '#')
            continue;

        Command cmd;
        parse_command(line, &cmd);

        if (cmd.args[0] == NULL)
            continue;

        if (!builtin_commands(&cmd))
            other_commands(&cmd);
    }

    free(line);
    return 0;
}
