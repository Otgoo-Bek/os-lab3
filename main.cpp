#include <iostream>
#include <fstream>
#include <string>
#include <thread>
#include <chrono>
#include <csignal>
#include <cstring>
#include <cstdlib>
#include <mutex>

#ifdef _WIN32
    #include <windows.h>
    #include <process.h>
    #define GET_PID GetCurrentProcessId
#else
    #include <unistd.h>
    #include <sys/file.h>
    #include <sys/wait.h>
    #define GET_PID getpid
#endif

// Глобальные переменные
int counter = 0;
bool running = true;
std::mutex log_mutex;
std::mutex counter_mutex;
std::string log_filename = "process_log.txt";
bool is_leader = false;
#ifdef _WIN32
    HANDLE child1_handle = NULL;
    HANDLE child2_handle = NULL;
#else
    pid_t child1_pid = 0;
    pid_t child2_pid = 0;
#endif

// Получить текущее время в формате: ГГГГ-ММ-ДД ЧЧ:ММ:СС.мс
std::string get_timestamp() {
    auto now = std::chrono::system_clock::now();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;
    std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tm;
    
    #ifdef _WIN32
        localtime_s(&tm, &t);
    #else
        localtime_r(&t, &tm);
    #endif
    
    char buffer[100];
    std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", &tm);
    
    char result[120];
    snprintf(result, sizeof(result), "%s.%03d", buffer, (int)ms.count());
    return std::string(result);
}

// Безопасная запись в лог
void log_message(const std::string& message) {
    std::lock_guard<std::mutex> lock(log_mutex);
    
    std::ofstream log_file(log_filename, std::ios::app);
    if (log_file.is_open()) {
        log_file << "[" << get_timestamp() << "] [PID=" << GET_PID() << "] " << message << std::endl;
        log_file.close();
    }
}

// Запустить копию программы с аргументом (тип копии)
void launch_copy(int copy_type) {
    #ifdef _WIN32
        char buffer[256];
        snprintf(buffer, sizeof(buffer), "main.exe %d", copy_type);
        
        STARTUPINFO si;
        PROCESS_INFORMATION pi;
        ZeroMemory(&si, sizeof(si));
        si.cb = sizeof(si);
        ZeroMemory(&pi, sizeof(pi));
        
        if (CreateProcessA(NULL, buffer, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
            if (copy_type == 1) child1_handle = pi.hProcess;
            else child2_handle = pi.hProcess;
            
            CloseHandle(pi.hThread);
        }
    #else
        pid_t pid = fork();
        if (pid == 0) {
            // Дочерний процесс — запускаем себя с аргументом
            char arg[10];
            snprintf(arg, sizeof(arg), "%d", copy_type);
            execl("./main", "./main", arg, NULL);
            _exit(1); // Если execl не сработал
        } else if (pid > 0) {
            if (copy_type == 1) child1_pid = pid;
            else child2_pid = pid;
        }
    #endif
}

// Проверить, завершился ли процесс
bool is_process_alive() {
    #ifdef _WIN32
        if (child1_handle == NULL && child2_handle == NULL) return false;
        
        DWORD exit_code1 = STILL_ACTIVE, exit_code2 = STILL_ACTIVE;
        if (child1_handle != NULL) GetExitCodeProcess(child1_handle, &exit_code1);
        if (child2_handle != NULL) GetExitCodeProcess(child2_handle, &exit_code2);
        
        return (exit_code1 == STILL_ACTIVE) || (exit_code2 == STILL_ACTIVE);
    #else
        if (child1_pid == 0 && child2_pid == 0) return false;
        
        int status;
        bool alive = false;
        
        if (child1_pid != 0) {
            pid_t result = waitpid(child1_pid, &status, WNOHANG);
            if (result == 0) alive = true; // Процесс 1 жив
            else if (result == child1_pid) child1_pid = 0; // Процесс 1 завершился
        }
        
        if (child2_pid != 0) {
            pid_t result = waitpid(child2_pid, &status, WNOHANG);
            if (result == 0) alive = true; // Процесс 2 жив
            else if (result == child2_pid) child2_pid = 0; // Процесс 2 завершился
        }
        
        return alive;
    #endif
}

// Обработчик сигнала завершения
#ifdef _WIN32
BOOL WINAPI console_handler(DWORD signal) {
    if (signal == CTRL_C_EVENT
|| signal == CTRL_BREAK_EVENT) {
        running = false;
        return TRUE;
    }
    return FALSE;
}
#else
void signal_handler(int signum) {
    running = false;
}
#endif

// Поток для обработки пользовательского ввода
void input_thread() {
    std::string command;
    while (running) {
        std::cout << "\nКоманда (set N = установить счетчик, quit = выход): ";
        std::getline(std::cin, command);
        
        if (command.substr(0, 4) == "set ") {
            try {
                int value = std::stoi(command.substr(4));
                {
                    std::lock_guard<std::mutex> lock(counter_mutex);
                    counter = value;
                }
                std::cout << "Счетчик установлен в " << value << std::endl;
            } catch (...) {
                std::cout << "Ошибка: введите число после 'set '" << std::endl;
            }
        } else if (command == "quit") {
            running = false;
            break;
        } else if (!command.empty()) {
            std::cout << "Доступные команды: 'set N', 'quit'" << std::endl;
        }
    }
}

// Копия 1: +10 к счетчику и завершается
void run_copy1() {
    log_message("КОПИЯ 1 ЗАПУЩЕНА");
    {
        std::lock_guard<std::mutex> lock(counter_mutex);
        counter += 10;
    }
    log_message("КОПИЯ 1: счетчик увеличен на 10 -> " + std::to_string(counter));
    log_message("КОПИЯ 1 ЗАВЕРШЕНА");
    exit(0);
}

// Копия 2: *2, ждет 2 сек, /2 и завершается
void run_copy2() {
    log_message("КОПИЯ 2 ЗАПУЩЕНА");
    {
        std::lock_guard<std::mutex> lock(counter_mutex);
        counter *= 2;
    }
    log_message("КОПИЯ 2: счетчик умножен на 2 -> " + std::to_string(counter));
    
    std::this_thread::sleep_for(std::chrono::seconds(2));
    
    {
        std::lock_guard<std::mutex> lock(counter_mutex);
        counter /= 2;
    }
    log_message("КОПИЯ 2: счетчик разделен на 2 -> " + std::to_string(counter));
    log_message("КОПИЯ 2 ЗАВЕРШЕНА");
    exit(0);
}

// Определить, является ли этот процесс "лидером" (первым запущенным)
bool acquire_leader_role() {
    #ifdef _WIN32
        HANDLE mutex = CreateMutexA(NULL, TRUE, "Global\\OS_LAB3_LEADER_MUTEX_2026");
        if (mutex == NULL) return false;
        
        DWORD wait_result = WaitForSingleObject(mutex, 0);
        if (wait_result == WAIT_OBJECT_0) {
            return true; // Мы лидер
        } else {
            CloseHandle(mutex);
            return false;
        }
    #else
        int fd = open("leader.lock", O_CREAT | O_RDWR, 0666);
        if (fd == -1) return false;
        
        if (flock(fd, LOCK_EX | LOCK_NB) == 0) {
            // Запишем наш PID в файл
            std::ofstream lock_file("leader.lock");
            lock_file << GET_PID();
            lock_file.close();
            return true; // Мы лидер
        } else {
            close(fd);
            return false;
        }
    #endif
}

int main(int argc, char* argv[]) {
    // Если запущены как копия — выполнить специфическое поведение
    if (argc > 1) {
        int copy_type = std::atoi(argv[1]);
        if (copy_type == 1) {
            run_copy1();
        } else if (copy_type == 2) {
            run_copy2();
        }
        return 0;
    }
    
    // Установка обработчика сигналов
    #ifdef _WIN32
        SetConsoleCtrlHandler(console_handler, TRUE);
    #else
        signal(SIGINT, signal_handler);
        signal(SIGTERM, signal_handler);
    #endif
    
    // Определяем лидера
    is_leader = acquire_leader_role();
    
    // Лог старта
    {
        std::lock_guard<std::mutex> lock(counter_mutex);
        log_message("ПРОЦЕСС ЗАПУЩЕН. Счетчик = " + std::to_string(counter));
    }
    if (is_leader) {
        log_message("ЭТОТ ПРОЦЕСС — ЛИДЕР (будет запускать копии и писать лог раз в секунду)");
    } else {
        log_message("ЭТОТ ПРОЦЕСС — НЕ ЛИДЕР (только обновляет счетчик и принимает команды)");
    }
    
    // Запускаем поток ввода
    std::thread input_thr(input_thread);
    
    // Таймеры
    auto last_300ms = std::chrono::steady_clock::now();
    auto
last_1sec = std::chrono::steady_clock::now();
    auto last_3sec = std::chrono::steady_clock::now();
    
    // Главный цикл
    while (running) {
        auto now = std::chrono::steady_clock::now();
        
        // 1. Каждые 300 мс увеличиваем счетчик
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_300ms).count() >= 300) {
            {
                std::lock_guard<std::mutex> lock(counter_mutex);
                counter++;
            }
            last_300ms = now;
        }
        
        // 2. Лидер: каждую секунду пишет в лог
        if (is_leader && std::chrono::duration_cast<std::chrono::milliseconds>(now - last_1sec).count() >= 1000) {
            int current;
            {
                std::lock_guard<std::mutex> lock(counter_mutex);
                current = counter;
            }
            log_message("ЛИДЕР: счетчик = " + std::to_string(current));
            last_1sec = now;
        }
        
        // 3. Лидер: каждые 3 сек запускает копии
        if (is_leader && std::chrono::duration_cast<std::chrono::milliseconds>(now - last_3sec).count() >= 3000) {
            if (is_process_alive()) {
                log_message("ПРЕДУПРЕЖДЕНИЕ: предыдущие копии ещё работают — новые не запускаем");
            } else {
                log_message("ЛИДЕР: запуск копий...");
                launch_copy(1);
                launch_copy(2);
            }
            last_3sec = now;
        }
        
        // Короткая пауза чтобы не грузить CPU
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    
    // Завершение
    if (input_thr.joinable()) input_thr.join();
    
    #ifdef _WIN32
        if (child1_handle != NULL) CloseHandle(child1_handle);
        if (child2_handle != NULL) CloseHandle(child2_handle);
    #endif
    
    {
        std::lock_guard<std::mutex> lock(counter_mutex);
        log_message("ПРОЦЕСС ЗАВЕРШЕН. Финальное значение счетчика = " + std::to_string(counter));
    }
    
    // Освободить лидерство (для Linux)
    #ifndef _WIN32
        int fd = open("leader.lock", O_CREAT | O_RDWR, 0666);
        if (fd != -1) {
            flock(fd, LOCK_UN);
            close(fd);
        }
    #endif
    
    return 0;
}
