using System.Diagnostics;
using System.Globalization;
using System.Text;
using ILGPU;
using ILGPU.Runtime;
using ILGPU.Runtime.Cuda;

namespace GpuTask;

internal static class Program
{
    private const int MaxValue = 100;
    private const int DefaultArraySize = 1_000_000;
    private const int DefaultRunCount = 5;
    private const int DefaultPassesPerRun = 20;

    private static readonly int[] DefaultWorkerCounts =
        [256, 512, 1_024, 2_048, 4_096, 8_192, 16_384];

    private static void Main(string[] args)
    {
        Console.OutputEncoding = Encoding.UTF8;

        try
        {
            Configuration configuration = ParseArguments(args);
            if (configuration.ShowHelp)
            {
                PrintHelp();
                return;
            }

            int[] numbers = CreateBoundedArray(configuration.ArraySize, out long expectedSum);
            double cpuAverageMilliseconds = BenchmarkCpu(
                numbers,
                configuration.RunCount,
                configuration.PassesPerRun,
                expectedSum);

            using Context context = Context.Create(builder => builder.Cuda());
            using CudaAccelerator accelerator = context.CreateCudaAccelerator(0);

            PrintHeader(configuration, accelerator, expectedSum, cpuAverageMilliseconds);

            Action<
                Index1D,
                ArrayView1D<int, Stride1D.Dense>,
                ArrayView1D<long, Stride1D.Dense>,
                int,
                int> sumKernel = accelerator.LoadAutoGroupedStreamKernel<
                    Index1D,
                    ArrayView1D<int, Stride1D.Dense>,
                    ArrayView1D<long, Stride1D.Dense>,
                    int,
                    int>(SumKernel);

            using MemoryBuffer1D<int, Stride1D.Dense> inputBuffer =
                accelerator.Allocate1D<int>(numbers.Length);

            Stopwatch uploadTimer = Stopwatch.StartNew();
            inputBuffer.CopyFromCPU(numbers);
            accelerator.Synchronize();
            uploadTimer.Stop();

            List<GpuResult> results = new();
            foreach (int workerCount in configuration.WorkerCounts)
            {
                results.Add(BenchmarkGpu(
                    accelerator,
                    sumKernel,
                    inputBuffer,
                    numbers.Length,
                    workerCount,
                    configuration.RunCount,
                    configuration.PassesPerRun,
                    expectedSum,
                    cpuAverageMilliseconds));
            }

            PrintResults(results, uploadTimer.Elapsed.TotalMilliseconds);

            if (results.Any(result => !result.IsCorrect))
            {
                Environment.ExitCode = 1;
            }
        }
        catch (Exception exception) when (
            exception is ArgumentException or InvalidOperationException or CudaException)
        {
            Console.Error.WriteLine($"Помилка: {exception.Message}");
            Console.Error.WriteLine("Використайте --help для перегляду параметрів.");
            Environment.ExitCode = 2;
        }
    }

    private static void SumKernel(
        Index1D index,
        ArrayView1D<int, Stride1D.Dense> numbers,
        ArrayView1D<long, Stride1D.Dense> partialSums,
        int arrayLength,
        int workerCount)
    {
        int workerIndex = index.X;
        long sum = 0;

        for (int elementIndex = workerIndex;
             elementIndex < arrayLength;
             elementIndex += workerCount)
        {
            sum += numbers[elementIndex];
        }

        partialSums[workerIndex] = sum;
    }

    private static GpuResult BenchmarkGpu(
        Accelerator accelerator,
        Action<
            Index1D,
            ArrayView1D<int, Stride1D.Dense>,
            ArrayView1D<long, Stride1D.Dense>,
            int,
            int> sumKernel,
        MemoryBuffer1D<int, Stride1D.Dense> inputBuffer,
        int arrayLength,
        int workerCount,
        int runCount,
        int passesPerRun,
        long expectedSum,
        double cpuAverageMilliseconds)
    {
        if (workerCount > arrayLength)
        {
            throw new ArgumentException(
                $"кількість GPU-потоків {workerCount:N0} перевищує розмір масиву {arrayLength:N0}");
        }

        using MemoryBuffer1D<long, Stride1D.Dense> partialBuffer =
            accelerator.Allocate1D<long>(workerCount);

        // Перший запуск компілює ядро та прогріває GPU, тому не входить у вимірювання.
        sumKernel(
            workerCount,
            inputBuffer.View,
            partialBuffer.View,
            arrayLength,
            workerCount);
        accelerator.Synchronize();

        double[] elapsedMilliseconds = new double[runCount];
        for (int runIndex = 0; runIndex < runCount; runIndex++)
        {
            Stopwatch timer = Stopwatch.StartNew();
            for (int pass = 0; pass < passesPerRun; pass++)
            {
                sumKernel(
                    workerCount,
                    inputBuffer.View,
                    partialBuffer.View,
                    arrayLength,
                    workerCount);
            }

            accelerator.Synchronize();
            timer.Stop();
            elapsedMilliseconds[runIndex] = timer.Elapsed.TotalMilliseconds / passesPerRun;
        }

        Stopwatch downloadTimer = Stopwatch.StartNew();
        long[] partialSums = partialBuffer.GetAsArray1D();
        downloadTimer.Stop();

        long totalSum = partialSums.Sum();
        double averageMilliseconds = elapsedMilliseconds.Average();

        return new GpuResult(
            workerCount,
            totalSum,
            expectedSum,
            averageMilliseconds,
            elapsedMilliseconds.Min(),
            elapsedMilliseconds.Max(),
            downloadTimer.Elapsed.TotalMilliseconds,
            cpuAverageMilliseconds / averageMilliseconds,
            totalSum == expectedSum);
    }

    private static double BenchmarkCpu(
        int[] numbers,
        int runCount,
        int passesPerRun,
        long expectedSum)
    {
        // Прогрів JIT-компілятора перед вимірюванням.
        _ = SumOnCpu(numbers);

        double[] elapsedMilliseconds = new double[runCount];
        for (int runIndex = 0; runIndex < runCount; runIndex++)
        {
            long sum = 0;
            Stopwatch timer = Stopwatch.StartNew();
            for (int pass = 0; pass < passesPerRun; pass++)
            {
                sum = SumOnCpu(numbers);
            }

            timer.Stop();
            if (sum != expectedSum)
            {
                throw new InvalidOperationException("контрольна сума CPU не збігається");
            }

            elapsedMilliseconds[runIndex] = timer.Elapsed.TotalMilliseconds / passesPerRun;
        }

        return elapsedMilliseconds.Average();
    }

    private static long SumOnCpu(int[] numbers)
    {
        long sum = 0;
        foreach (int number in numbers)
        {
            sum += number;
        }

        return sum;
    }

    private static int[] CreateBoundedArray(int length, out long expectedSum)
    {
        int[] numbers = new int[length];
        long sum = 0;

        for (int index = 0; index < length; index++)
        {
            int value = index % MaxValue + 1;
            numbers[index] = value;
            sum += value;
        }

        expectedSum = sum;
        return numbers;
    }

    private static void PrintHeader(
        Configuration configuration,
        Accelerator accelerator,
        long expectedSum,
        double cpuAverageMilliseconds)
    {
        Console.WriteLine("Додаткове завдання — паралельне підсумовування масиву на GPU");
        Console.WriteLine(new string('=', 82));
        Console.WriteLine($"GPU: {accelerator.Name}");
        Console.WriteLine($"Тип прискорювача: {accelerator.AcceleratorType}");
        Console.WriteLine($"Розмір масиву: {configuration.ArraySize:N0} елементів");
        Console.WriteLine($"Запусків для конфігурації: {configuration.RunCount}");
        Console.WriteLine($"Проходів в одному запуску: {configuration.PassesPerRun}");
        Console.WriteLine($"Контрольна сума: {expectedSum:N0}");
        Console.WriteLine($"Середній час CPU: {cpuAverageMilliseconds:F6} мс");
        Console.WriteLine();
    }

    private static void PrintResults(
        IReadOnlyList<GpuResult> results,
        double uploadMilliseconds)
    {
        Console.WriteLine("Порівняння конфігурацій GPU");
        Console.WriteLine(new string('-', 104));
        Console.WriteLine(
            $"{"Потоків",10} {"Сер. GPU, мс",14} {"Мін., мс",12} {"Макс., мс",12} " +
            $"{"GPU→CPU, мс",14} {"Прискорення",14} {"Стан",12}");
        Console.WriteLine(new string('-', 104));

        foreach (GpuResult result in results)
        {
            Console.WriteLine(
                $"{result.WorkerCount,10:N0} " +
                $"{result.AverageMilliseconds,14:F6} " +
                $"{result.MinMilliseconds,12:F6} " +
                $"{result.MaxMilliseconds,12:F6} " +
                $"{result.DownloadMilliseconds,14:F6} " +
                $"{result.SpeedupVsCpu,13:F3}× " +
                $"{(result.IsCorrect ? "УСПІШНО" : "ПОМИЛКА"),12}");
        }

        Console.WriteLine(new string('-', 104));
        GpuResult fastest = results.MinBy(result => result.AverageMilliseconds)!;
        Console.WriteLine($"Передавання масиву CPU→GPU: {uploadMilliseconds:F6} мс");
        Console.WriteLine(
            $"Найшвидша конфігурація: {fastest.WorkerCount:N0} GPU-потоків, " +
            $"{fastest.AverageMilliseconds:F6} мс");
        Console.WriteLine($"Прискорення відносно послідовного CPU: {fastest.SpeedupVsCpu:F3}×");
        Console.WriteLine($"Отримана сума: {fastest.TotalSum:N0}");
        Console.WriteLine($"Перевірка: {(fastest.IsCorrect ? "УСПІШНО" : "ПОМИЛКА")}");
    }

    private static Configuration ParseArguments(string[] args)
    {
        int arraySize = DefaultArraySize;
        int runCount = DefaultRunCount;
        int passesPerRun = DefaultPassesPerRun;
        int[] workerCounts = DefaultWorkerCounts;
        bool showHelp = false;

        for (int index = 0; index < args.Length; index++)
        {
            switch (args[index])
            {
                case "--size":
                    arraySize = ParsePositiveInt(ReadNextValue(args, ref index), "--size");
                    break;
                case "--runs":
                    runCount = ParsePositiveInt(ReadNextValue(args, ref index), "--runs");
                    break;
                case "--passes":
                    passesPerRun = ParsePositiveInt(ReadNextValue(args, ref index), "--passes");
                    break;
                case "--workers":
                    workerCounts = ParseWorkerCounts(ReadNextValue(args, ref index));
                    break;
                case "--help":
                case "-h":
                    showHelp = true;
                    break;
                default:
                    throw new ArgumentException($"невідомий параметр «{args[index]}»");
            }
        }

        if (workerCounts.Any(workerCount => workerCount > arraySize))
        {
            throw new ArgumentException("кожне значення --workers має бути не більшим за --size");
        }

        return new Configuration(arraySize, runCount, passesPerRun, workerCounts, showHelp);
    }

    private static string ReadNextValue(string[] args, ref int index)
    {
        if (index + 1 >= args.Length)
        {
            throw new ArgumentException($"для параметра {args[index]} не вказано значення");
        }

        index++;
        return args[index];
    }

    private static int ParsePositiveInt(string value, string parameterName)
    {
        if (!int.TryParse(
                value,
                NumberStyles.Integer,
                CultureInfo.InvariantCulture,
                out int result) || result <= 0)
        {
            throw new ArgumentException($"{parameterName} має бути додатним цілим числом");
        }

        return result;
    }

    private static int[] ParseWorkerCounts(string value)
    {
        int[] counts = value
            .Split(',', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries)
            .Select(item => ParsePositiveInt(item, "--workers"))
            .Distinct()
            .Order()
            .ToArray();

        if (counts.Length == 0)
        {
            throw new ArgumentException("--workers має містити хоча б одне значення");
        }

        return counts;
    }

    private static void PrintHelp()
    {
        Console.WriteLine("Додаткове завдання — обчислення на графічному процесорі");
        Console.WriteLine();
        Console.WriteLine("Параметри:");
        Console.WriteLine("  --size N                  розмір масиву, типово 1000000");
        Console.WriteLine("  --runs N                  кількість запусків, типово 5");
        Console.WriteLine("  --passes N                проходів у запуску, типово 20");
        Console.WriteLine("  --workers A,B,C           кількості логічних GPU-потоків");
        Console.WriteLine("  -h, --help                показати довідку");
        Console.WriteLine();
        Console.WriteLine("Приклад:");
        Console.WriteLine("  dotnet run -c Release -- --size 1000000 --workers 256,1024,4096,16384");
    }

    private sealed record Configuration(
        int ArraySize,
        int RunCount,
        int PassesPerRun,
        int[] WorkerCounts,
        bool ShowHelp);

    private sealed record GpuResult(
        int WorkerCount,
        long TotalSum,
        long ExpectedSum,
        double AverageMilliseconds,
        double MinMilliseconds,
        double MaxMilliseconds,
        double DownloadMilliseconds,
        double SpeedupVsCpu,
        bool IsCorrect);
}
